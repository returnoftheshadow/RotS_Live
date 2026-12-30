# Shape Mob Command

`shape mob` is the in-game tool for creating or modifying mobile prototypes.
Mob definitions live in `world/mob/<zone>.mob`. This guide describes the
shaping interface, every editable field, and the conventions expected by
Return of the Shadow. The in-game `help shape mob <n>` entries (`shap_tbl`)
cover the same fields in short form.

## Prerequisites

- **Permissions**: you must have builder rights for the zone (`get_permission`).
- **Files and vnums**: zone files are created outside the game. You shape a mob
  by its vnum: `shape mob 1350` loads #1350, or, if the file `13.mob` has no
  #1350 yet, starts a blank mob with that number ("could not find mob #1350,
  created it"). `/save` then writes it into its place in the file. A mistyped
  vnum therefore starts a new mob instead of reporting an error.
- **Reference mob**: for quick sanity checks, keep another mob with similar
  behaviour handy and compare stats with `/50`.

## Workflow overview

| Action | Command |
|--------|---------|
| Load/create | `shape mob <vnum>` (see Prerequisites). |
| Mode toggle | The editor opens in simple mode. `/simple` toggles between simple (fields 1–13) and extended editing. |
| Show menu | `/0` (or any unused field number) prints the field list for the current mode. A word that is not a command (e.g. `/help`) prints the command list. |
| Edit field | `/<number>` asks for the field on the **next** line. Anything typed after `/N` on the same line is ignored. |
| List current values | `/50` lists the whole mob; `/49` runs the guided creation sequence. |
| Save & implement | `/save` writes to disk (after a backup); `/implement` pushes the mob into the running game; `/done` does save → implement → free. |
| Exit without saving | `/free`. |

`/done` stops if the save fails (no permission, missing backup folder, file
error): it prints `Not saved - still shaping. Fix the problem and /done again,
or /free to discard.` and keeps your edits.

### Disabled commands

These commands did harm and are turned off. Each one answers with exactly what
was typed, e.g. `"/delete" has been disabled due to a bug.`:

- `/delete` (any arguments)
- `/new <zone>` and `shape mobile new <zone>` (picked last vnum + 1, which could
  run past the zone's range)
- `/add <anything>` (could write the mob into any file). Plain `/add` still
  works and simply saves.
- `shape recalc_mobile` (rewrote every mob file from level and shut down)

`shape master_mobile <idnum>` / `shape master_object <idnum>` (Greater God and
up) set the one player who may shape any mob / object. With no number they now
change nothing and show the current master and the usage line.

`/recalculate` needs at least `/recalc`; `/r` alone shows the command list.

### Answering prompts

- Single-line text: the whole line is stored. A blank line keeps the old value.
  `%q` empties the field (refused for `/1` and `/2`, see below). `#` becomes
  `+` and `~` becomes `-`.
- Multi-line text (`/4`): the shared editor. `%e` saves, `%q` aborts and keeps
  the old text, `%r` shows the text so far, `%f` formats, `%h` shows the
  field's `man shape` entry and then the editor commands. The editor lists all
  its commands when it opens (`%d` removes the last line, `%l` moves the
  cursor, `%s<old>~<new>` replaces). `/42` (options) uses the same editor but
  refuses `%f`. Some `/42` settings work on any mob, whatever its program: the
  walker settings (`walker_type=`, `walker_rooms=`, `walker_move_chance=`,
  `path_complete_extract=`, `path_complete_message=`, `continue_wandering=`);
  see `docs/systems/mob-walkers.md`.
- Numbers: a plain number sets the value; `+5` adds; `-5` **subtracts** (except
  the fields that accept negatives, below); `p7` sets bit 7 and `m7` clears it.
  Several go in one answer, left to right (`p1 p7 m2`); the list stops at the
  first word that is not `p`/`m` plus a bit 0-31, and says so. A blank line
  keeps the value. Any other word keeps the value silently.
- A line or number prompt ends with `(%h = help)` when its field has a help
  entry. `%h` at a line or number prompt shows that field's `man shape` entry and asks
  again; nothing changes.
- Negative values: `/7` alignment, `/27` saving throw and `/32` perception take
  `-N` as the value `-N` (e.g. `-300`), not as "subtract N".
- Every prompt shows the current value; the fields with several numbers
  (`/9`, `/10`, `/28`) show a `Current:` line.

## Simple-mode fields

| `/n` | Field | Notes |
|------|-------|-------|
| `/1` | Aliases | Keywords separated by spaces (`gate guard human`), not commas. Can't be emptied with `%q` ("Aliases can't be empty."). |
| `/2` | Reference description | The name used in messages (`a surly orc guard`). Can't be emptied with `%q`. Boot lowercases a leading A/An/The; `/implement` does not. |
| `/3` | Room line | Shown in the room only while the mob is in its **default position** (`/17`); otherwise the game shows the reference description plus the position. Capitalise and end with a period. |
| `/4` | Detailed description | The text shown by `look <mob>`. |
| `/5` | Mob flags | Bitvector; the prompt lists the flags to use (see "Mob flags"). |
| `/6` | Affects | Bitvector; the prompt lists the affects to use (see "Affect flags"). |
| `/7` | Level | Does **not** recalculate stats; use `/recalculate` for that. |
| `/8` | Sex | Letter: `n`, `m` or `f`. The prompt shows the current letter; blank keeps it; digits are rejected ("Unrecognized sex."). |
| `/9` | Race | Must be 0–20 ("Race must be 0-20. dropped."). The prompt lists the races. |
| `/10` | Body type | Must be 0–15 (see "Body types"). |
| `/11` | Race aggression | Race bitvector (`p<race#>`). |
| `/12` | Butcher item | Object vnum given by butchering; `0` = none. |
| `/13` | Spirit | Spirit points (see extended `/40`). |
| `/49` | Guided creation sequence | See below. |
| `/50` | List | Prints the simple-mode fields. |

## Extended-mode field reference

| `/n` | Field | Description / Notes |
|------|-------|---------------------|
| `/1` – `/6` | Same as simple mode. |
| `/7` | Alignment | `specials2.alignment`, `-1000..1000`; good is `>= 100`, evil `<= -100`. `-N` sets a negative value. |
| `/8` | Level | Combat level. Does not recalculate stats. |
| `/9` | OB, parry, dodge | Three numbers (`OB PARRY DODGE`). Shows `Current:`; blank keeps. Negatives work here. Fewer than three numbers: "three numbers required. dropped". |
| `/10` | Hit points | `MIN_HIT MAX_HIT`; each copy rolls between the two when it loads. Shows `Current:`; blank keeps. |
| `/11` | Damage | Added ×10 to each melee hit (`points.damage`). |
| `/12` | Attack speed (energy regen) | `points.ENE_regen`: energy gained per pulse; higher = faster attacks. Divided by 5 it is the attack speed players see on themselves. `/recalculate` sets `70 + 2 × level`; a new mob starts at 0. |
| `/13` | Gold | Coins moved to the corpse, in **copper** (1000 = 1 gold). |
| `/14` | Experience | Base kill experience (`points.exp`). Use `/recalculate` as a starting point. |
| `/16` | Position | The pose it loads in. Only `4` sleeping, `5` resting, `6` sitting, `8` standing are accepted ("Position must be 4, 5, 6 or 8. dropped."). |
| `/17` | Default position | The pose it returns to, and the pose in which `/3` is shown. Same four values. Below standing cuts exp by 1/20. |
| `/18` | Sex | Letter `n`, `m`, `f` (as simple `/8`). |
| `/19` | Race | 0–20 (as simple `/9`). Drives side-based aggression, racial perception and race-bit checks. |
| `/20` | Race aggression | Race bitvector (see "Race aggression"). |
| `/21` | Weight | In 1/100 lb (`score` shows weight/100 as lb). Corpse weight, mount load, bash, block. |
| `/22` | Height | Centimetres. Display only for mobs. |
| `/23` | Prof | One number (`player.prof`, 0–255). For NPCs it only shows in `stat` (Normal/Undead). |
| `/24` | Stamina (mana) | `abilities.mana`, the pool for mage-type spells. |
| `/25` | Move points | `abilities.move`. |
| `/26` | Body type | 0–15 (as simple `/10`). |
| `/27` | Saving throw | Positive = less spell damage (damage × 20/(20+s)); negative = more. `-N` sets a negative value. |
| `/28` | Stats | `STR INT WILL DEX CON LEA`, six numbers. Shows `Current:`; blank keeps. Stored as signed bytes (above 127 wraps); `0` or less becomes 17 when the mob loads. |
| `/29` | Program number | If flag bit 0 (SPEC) is set: a spec-proc number (see "Special procedures"). Otherwise a mudlle program vnum; `0` = none. For hard-coded guildmasters it is the guild list number instead. |
| `/30` | Language | Index: `0` common, `1` animal, `2` human, `3` orc. Anything above 3 is stored as 3. |
| `/31` | Butcher item | Object vnum given by butchering; `0` = nothing of value. |
| `/32` | Perception | `0`–`100`, or `-1` for the racial default (see "Perception defaults"). `-1` can be typed directly. |
| `/33` | Room death cry | `act()` text sent to the room on death (`$n` = the mob). `%q` = no message. |
| `/34` | Adjacent-room death cry | Sent to rooms reachable through open exits. `%q` = no message. Spec procs herald (28) and wolf summoner (26) reuse this text. |
| `/35` | Corpse | Object vnum used as the corpse; `0` (or a vnum that doesn't exist) = the generic corpse. |
| `/36` | Resistances | Bitvector of groups; the prompt lists them (see "Resistances"). |
| `/37` | Vulnerabilities | Same groups as `/36`. |
| `/38` | Script | Script vnum (`world/scr`, see `docs/shape_script.md`); `0` = none. Separate from `/29`. |
| `/39` | Roleplay flag | Race bitmask (`RP_RACE_CHECK`): when non-zero, guildmasters, shopkeepers (classic and barter), receptionists and gatekeepers serve only races whose bit is set. `0` = no restriction. |
| `/40` | Spirit | Spirit points spent when the mob casts cleric/mystic spells and curse. |
| `/41` | Will teach | Race bitmask for guildmasters (`WILL_TEACH`): the races this guildmaster teaches. Only matters for guildmaster mobs. |
| `/42` | Options | Text field with settings for the mob's program, one per line. Some work on any mob. |
| `/49` | Guided creation | See below. |
| `/50` | List | Prints every field. |

## The `/49` sequence

`/49` walks: `/1` aliases → `/2` → `/3` → `/4` → `/8` level → `/50` list →
recalculate. **The recalculation is applied before it asks** "Stats were reset
from level. Edit them now?" — answering N does not undo it, so running `/49` on
an existing mob wipes its hand-set stats, unless it has NORECALC (`/5` `p19`). On Y it continues in extended mode
with `/23`–`/28`, `/9`, `/10`, `/29`. A blank answer to `/9`, `/10` or `/28`
keeps the values and moves on. It never visits flags, affects, alignment,
damage/regen/gold/xp, positions, sex, race, aggression, weight/height or
`/30`–`/41`.

## `/recalculate`

Resets from level: stamina, moves, hit points, OB/parry/dodge, damage, energy
regen, experience, saving throw, all six stats (`7 + level/2`), both positions
(standing) and language. Language by race: human/dwarf/elves/hobbit → 2 human,
beorning → 1 animal, uruk/harad/orc/magus → 3 orc, easterling → 0 common,
anything else → 1 animal.

On a mob with NORECALC (`/5` flag 19) it changes nothing and says so; clear the flag (`m19`) to
recalculate it anyway.

## Mob flags (`/5`)

Bit numbers are the `MOB_*` values in `src/structs.h`; the names are what
`stat` shows. The `/5` prompt lists them.

| Bit # | Flag | Description |
|-------|------|-------------|
| 0 | SPEC | Runs the special procedure set in /29; see MAN SHAPE MOB2 29. |
| 1 | SENTINEL | Does not wander; with CHASE (p22) it still chases. |
| 2 | SCAVENGER | Picks up items lying around. |
| 4 | NOBASH | Cannot be bashed. |
| 5 | AGGR | Attacks players it sees; p13 p14 p15 limit it to an alignment. |
| 6 | STAY-ZONE | Does not leave its zone, even to chase. |
| 7 | WIMPY | Flees below a fifth of its health; with AGGR (p5) it attacks only sleepers. |
| 8 | STAY-TYPE | Stays in rooms of its sector type (water, forest...). |
| 9 | MOUNT | Can be ridden, and ignores AGGR; while ridden it does not wander or chase. |
| 10 | CAN_SWIM | Crosses water without a boat. |
| 11 | MEMORY | Remembers players who attack it, and attacks them when it sees them; add CHASE (p22) to go after them. |
| 12 | HELPER | Joins other mobs' fights in the room: against races it is aggressive to (`/20`, simple `/11`), or beside a mob of its own alignment (not neutral) that is not itself aggressive to its foe's race. |
| 13 | AGGR_EVIL | Use with AGGR (p5): attacks evil players. |
| 14 | AGGR_NEUT | Use with AGGR (p5): attacks neutral players. |
| 15 | AGGR_GOOD | Use with AGGR (p5): attacks good players. |
| 16 | BODYGUARD | Rescues its master and its followers, and joins its master's fights. |
| 17 | WRAITH (`MOB_SHADOW`) | A spirit: normal weapons pass through it. Hiding and darkness do not matter to it; it notices players by their perception (low is rarely noticed). |
| 18 | SWITCH | In a fight, may turn to another of its attackers. |
| 19 | NORECALC | Keeps hand-set stats: `/recalculate` will not change them. |
| 20 | ACTIVE | Acts every 3 seconds instead of about every 24: an AGGR mob attacks almost at once, a wanderer or chaser moves much faster. |
| 22 | CHASE | Use with MEMORY (p11): goes after the attackers it remembers. |
| 23 | ORC_FRIEND | Can be recruited by common orcs. |
| 24 | RACE_GUARD | Keeps players of other races out of its room. |
| 25 | ASSISTANT | Joins its master's fights; does not rescue. |

Use `p<number>` / `m<number>` to toggle bits, or enter the summed integer.

## Affect flags (`/6`)

These map to the `AFF_*` bitvector (`src/structs.h`); names as `stat` shows
them. The `/6` prompt lists them.

| Bit # | Flag | Effect |
|-------|------|--------|
| 1 | INFRA | Sees in the dark; without it, it cannot see players in a dark room. |
| 2 | SNEAK | Often leaves and arrives unnoticed. |
| 8 | TWO-HANDED | Holds its weapon in both hands, and hits harder. |
| 9 | INVIS | No mortal can see it, and no spell helps. |
| 10 | MOONVISION | Sees outdoors at night when there is moonlight. |
| 13 | BREATHE | Breathes underwater. |
| 18 | FLYING | Leaves no tracks, and crosses water without a boat. |
| 25 | EVASION | Harder to hit; more so the higher its level. |
| 29 | CONCENTR | Stronger in mental fights, the higher its level. |

Setting an affect grants it permanently — use with caution.

## Alignment guidelines

Alignment (`/7`) is used by the AGGR_EVIL/NEUT/GOOD flags and by exp scaling.
Rough ranges:

| Race type | Recommended range |
|-----------|-------------------|
| Elves | `+200` to `+350` |
| Dwarves / Hobbits | `+150` to `+300` |
| Humans | `+100` to `+200` |
| Neutral creatures | `-100` to `+100` |
| Wargs | `-100` to `-200` |
| Orcs / Uruks | `-200` to `-350` |

Type `-300` to set -300 directly. Avoid values beyond ±500 unless the mob is a
unique lore figure.

## Race aggression (`/20`, simple `/11`)

A bitvector over race numbers: the mob attacks anyone, PC or NPC, whose race bit
is set (`p<race#>`). This check runs before the AGGR flags, so it also targets
NPCs.

| Target | Bit # | Value |
|--------|-------|-------|
| God | 0 | 1 |
| Human | 1 | 2 |
| Dwarf | 2 | 4 |
| Wood elf | 3 | 8 |
| Hobbit | 4 | 16 |
| High elf | 5 | 32 |
| Beorning | 6 | 64 |
| Uruk | 11 | 2048 |
| Harad | 12 | 4096 |
| Orc | 13 | 8192 |
| Easterling | 14 | 16384 |
| Uruk-Lhuth (Magus) | 15 | 32768 |
| Undead | 16 | 65536 |
| Olog-hai | 17 | 131072 |
| Haradrim | 18 | 262144 |
| Troll | 20 | 1048576 |

`126` (bits 1–6) targets every "whitie" race including Beornings; `456704`
(bits 11–15, 17, 18) targets the "darkie" races including Olog-hai and
Haradrim. The same bits are used by `/41` and `/39`.

## Races (`/19`, simple `/9`)

`0` god/animal, `1` human, `2` dwarf, `3` wood elf, `4` hobbit, `5` high elf,
`6` beorning, `11` uruk-hai, `12` harad, `13` orc, `14` easterling,
`15` uruk-lhuth, `16` undead, `17` olog-hai, `18` haradrim, `20` troll.
7–10 and 19 are unused. Values outside 0–20 are refused by the editor; a mob
file with a race outside 0–20 logs `MOB ERROR: mobile #N: race R out of range
0-20` at boot (the file is left as it is).

## Body types (`/26`, simple `/10`)

| Value | Description |
|-------|-------------|
| 0 | No hit locations. |
| 1 | Humanoid (head, body, arms, hands, legs, feet). Required by some mental spells. |
| 2 | Quadruped (the animal type): no skills, bonus move regeneration. |
| 3 | Head, body and eight legs. |
| 4 | Bird (wings and claws). |
| 5–14 | Unused; behave like 0. |
| 15 | Bear form. |

Values above 15 are refused ("Body type must be 0-15. dropped.").

## Butcher items (`/31`, simple `/12`)

The object vnum copied to the corpse for butchering. `0` gives "nothing of
value". The corpse stores it as a short, so vnums above 32767 do not work.

## Languages (`/30`)

The editor stores an index into `language_skills[]`:

| Value | Language |
|-------|----------|
| 0 | Common (everyone understands) |
| 1 | Animal |
| 2 | Human |
| 3 | Orc |

Boot reads anything outside 1–3 as 0 (common). Many older mobs have 121–123
saved (an old `/recalculate` bug); they play as common, and the editor now
loads them as 0 so a re-save keeps them common.

## Perception defaults (`/32`)

`-1` uses the racial default from `get_race_perception`:

| Race | Default |
|------|---------|
| High elf | 100 |
| Wood elf | 50 |
| Undead | 60 |
| Orc | 10 |
| Dwarf, god/animal (0) | 0 |
| Other races | 30 |

`MOB_SHADOW` (flag 17) forces 100. Any other value is clamped to 0–100.

## Death cries & corpses (`/33`–`/35`)

- `/33` – in-room death cry, an `act()` string (`$n` = the mob). With no text
  set, the game sends "Your blood freezes as you hear <mob>'s death cry."
  `%q` stores an empty cry, which sends **no** message.
- `/34` – sent to each room reachable through an open exit. Default "Your blood
  freezes as you hear someone's death cry." `%q` = no message.
- `/35` – corpse vnum. `0` uses the generic corpse.

## Resistances and vulnerabilities (`/36`/`/37`)

Fields `/36` (resistance) and `/37` (vulnerability) are bitvectors. Each bit is a
`RESIST_*` id (`structs.h`), which is **not** the same list as the `PLRSPEC_*`
specialization ids — the two diverged, which is why `skill_data` carries the
resist id explicitly. Bits are shared with the object resist/vuln flags, and the
editor prompts list them:

| Bit # | Element | Value |
|-------|---------|-------|
| 0 | Ungrouped / general | 1 |
| 1 | Fire | 2 |
| 2 | Cold | 4 |
| 3 | Regeneration | 8 |
| 4 | Protection | 16 |
| 5 | Animals | 32 |
| 6 | Stealth | 64 |
| 7 | Physical (also hit/crush weapon damage and archery) | 128 |
| 8 | Teleport | 256 |
| 9 | Illusion | 512 |
| 10 | Lightning | 1024 |
| 11 | Mind | 2048 |
| 12 | Dark | 4096 |

The fields are shorts, so bits 16 and up are lost; bits 13–15 have no name and no
consumer, so leave them clear.
Most of these hooks are only consulted by a handful of spells/skills; when in
doubt, leave both vectors at 0.

### These two fields are flag-only — they carry no strength

A bit is all-or-nothing. A mob that sets the fire resistance bit resists fire by
the flat built-in amount; a mob that sets the fire vulnerability bit takes the
flat extra. **There is no way to write "80 % resistant to fire" into a `.mob`
record.**

This is a format limitation, not an oversight in the editor. The mob record has
no affect list at all: `parse_mobile` (`db.cpp`) ends each record immediately
after the `language perception resistance vulnerability script_number spirit
will_teach` line and moves straight to the next `#vnum`. Objects carry
`MAX_OBJ_AFFECT` `A <location> <modifier>` slots in the `.obj` file; mobs have
no equivalent, and `shapemob` therefore has no affect editor — rows `/36` and
`/37` edit the raw bitvectors and nothing else.

### How to give a mob a graded resistance

Put it on an item the mob wears. Object affect `A 27 <modifier>` is
`APPLY_SPELL`, whose modifier encodes `strength * 256 + spell_number`; the
resist spells are 161–166 (fire, cold, lightning, illusion, physical, dark).
Zone command `E` equips the object onto the last loaded mob and calls
`equip_char` (`zone.cpp:844`), which fires `APPLY_SPELL` exactly as it does for
a player — so the mob ends up with a real graded resistance affect.

A worn item and the mob's own bit are independent sources, and the higher one
applies. The bit is worth the flat third, so a weaker elemental item changes
nothing. Against melee the physical bit misses one hit in three, so it averages
about 22%, and a physical item above that applies on every melee hit instead.
Arrows and wild swings never miss the bit. See `docs/systems/magic-system.md`
for the element list and how a resistance's strength is applied.

## Special procedures (`/29` with flag bit 0)

With SPEC set, `/29` picks a built-in behaviour:

| ID | Behaviour |
|----|-----------|
| 1 | Snake (poisons on hit). |
| 2 | Gatekeeper. |
| 3 | Cleric caster. |
| 4 | Mage caster. |
| 5 | Warrior. |
| 6 | Gatekeeper 2. |
| 7 | Jig. |
| 8–13 | Exit blockers (north/east/south/west/up/down). |
| 14 | Resetter. |
| 15 | Ranger (old). |
| 16 | Trap reactor. |
| 17 | Gatekeeper (no knock). |
| 18 | Ar-Tarthalon. |
| 19 | Ghoul. |
| 20–23 | Vampire huntress / Thuringwethil / vampire doorkeeper / vampire killer. |
| 24 | Healing plant. |
| 25 | Vortex elevator. |
| 26 | Wolf summoner. |
| 27 | Reciter. |
| 28 | Herald. |
| 29 | Postmaster. |
| 30 | Dragon. |
| 31 | Mage caster (spec). |
| 32 | Ranger (new). |
| 33 | Barter vendor: sells items for other items. Settings in `/42`; see `docs/systems/barter-vendors.md`. |
| 34 | Banker: keeps the players' vaults. Settings in `/42` (`hours=`, `fee=` in copper, `maxdays=`, `racial_markup=`); see `docs/systems/bank.md`. |

`/implement` puts a changed `/29` into play for mobs loaded from then on, every
time you implement (it used to take effect only on the first implement after a
reboot). Copies already in the game keep what they have. Spec procs attached by
vnum in the code (guildmasters, receptionists, postmasters, shopkeepers) are
not changed by shaping; for a hard-coded guildmaster `/29` is the guild list
number.

## Best practices

- **Use `/recalculate` cautiously**: it resets combat stats, stats, positions
  and language from the level. Set NORECALC (`/5` `p19`) on a mob with hand-set stats.
- **Match zone expectations**: compare your mob's `/50` with similar creatures
  already in the zone.
- **Body type matters**: choose the right `/26` for hit locations.
- **Programs vs scripts**: `/29` and `/38` are separate systems; check which one
  a mob uses before changing behaviour (`docs/data-formats/mudlle-and-scripts.md`).
- **Training mobs**: `/41` only matters for hard-coded guildmasters. `/39` works for them too, and also for shopkeepers, receptionists and gatekeepers.

## Example: Updating a city guard

Goal: a level-40 human guard who attacks orcs, standing at the gate. Each field
number is typed on its own line; the value goes on the **next** line.

```text
shape mob 4005
/simple                     (switch to extended mode)
/1
gate guard human
/2
a vigilant gate guard
/3
A vigilant gate guard watches the traffic.
/5
p1 p6                       (SENTINEL, STAY-ZONE)
/5
p12                         (HELPER)
/7
200
/8
40
/9
95 60 20                    (OB parry dodge)
/10
1200 1500                   (min/max hit)
/11
28
/12
150
/16
8                           (standing)
/17
8
/18
m
/19
1                           (human)
/20
p13                         (aggressive to orcs)
/26
1                           (humanoid)
/27
-10                         (sets -10)
/28
35 20 25 30 32 25
/38
4206                        (gatekeeper script)
/50
/save
/implement
```

After shaping, add the mob to the zone file with an `M` command and kit it
with `K`/`E`.

## Example: Mountable warg for an orc patrol

```text
shape mob 4802
/simple
/5
p9                          (MOUNT)
/5
p11 p22                     (MEMORY, CHASE)
/8
32
/19
13                          (orc)
/26
2                           (quadruped)
/32
5
/50
/save
/implement
```
