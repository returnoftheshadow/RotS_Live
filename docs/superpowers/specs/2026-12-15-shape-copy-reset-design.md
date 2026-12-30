# Shape copy and shape reset: design

Date: 2026-12-15. Status: design, awaiting approval. Nothing built.

## Intent

Builders need two new shaping commands:

- **copy**: write one record's data onto another number of the same type. Used to fix large
  bugged scripts (copy a good script over a bad one) and to put items into the right vnum range
  after they were built in the wrong one.
- **reset**: put one record back to the blank record the editor starts a fresh number with
  ("golem" mob, "gizmo" object, empty room, empty script).

They are two separate commands. Each changes exactly one record: the one it is aimed at.

## Commands

```
shape copy  <type> <from> <to>
shape reset <type> <number>
```

`<type>` is `object`, `mobile`, `room` or `script`. Every word can be shortened, the way
`shape` already accepts `mob`, `obj` and `r` for the type:

- `copy` accepts any prefix (`c`, `co`, ...). No existing `shape` word starts with `c`.
- `reset` needs at least `re`: `r` and `ro...` keep meaning `room`, as they do today.
- The type word uses the same prefix rules as today's `shape <type>`.

Examples: `shape c o 1350 1360`, `shape re mob 2210`.

## Goals

- Copy writes the source's data onto the target number and saves it to the target's file.
- Reset writes the blank record over the number and saves it to that number's file.
- Both ask yes/no first, then write straight away. The builder is not left shaping anything.
- Both go through the same save and in-game update the editors already use (`replace_*` +
  `implement_*`), so the file backup, the rights check, the record format and the in-game
  prototype update behave exactly as with a hand-made `/save` + `/implement`.

## Non-goals and anti-goals

- **Copy is not move.** The source record is never changed. Nothing is cleared automatically.
- Neither command edits anything else: zone commands, shops, mob script numbers, exits in other
  rooms and so on keep pointing where they pointed. The builder updates those by hand.
- Copy and reset never run one after the other on their own.
- No zones (`shape copy zone` is refused as an unknown type). Zone copy, a whole-zone disable
  setting, and a per-command disabled flag are follow-ups, not part of this work.
- No `program` (old mudlle) support.
- Shaping never creates world files: if the target number's file does not exist, the command
  refuses.

## Rules

Rights: the builder needs rights on the **target** zone only (`get_permission(target / 100)`,
or object/mob master as today). Copying from someone else's zone needs no rights there, so any
builder can make variants of other builders' mobs. Builders below `LEVEL_GOD` may use both
commands on rooms only, the same as `shape` today.

| Case | copy | reset |
|---|---|---|
| The port has not turned them on (game option `shape_copy`, default 0) | refuse, before anything else: "Copy and reset are off on this port (gameoptions shape_copy)." They are meant for the test/builder port only | same |
| Builder is already shaping something | refuse, same message as `shape` today | same |
| Type is not obj/mob/room/script (incl. zone, program) | refuse, list the four types | same |
| Below `LEVEL_GOD`, type not room | refuse, same message as `shape` today | same |
| Wrong number of arguments / not numbers | refuse, show usage | same |
| `from == to` | refuse | n/a |
| Source number has no record in its file | refuse ("no <type> <from>") | n/a |
| Number to reset has no record in its file | n/a | refuse (reset does not create) |
| Target file does not exist | refuse (shaping never creates files) | same |
| No rights on the target zone | refuse, before the confirm prompt | same |
| Target exists in file | confirm prompt says it will be overwritten | confirm prompt |
| Target object has skins, and the source is a skin, a key or a note | refuse, before the confirm prompt, with the editor's message: those skins would load as plain objects at the next reboot | n/a (a gizmo can have skins) |
| Source is a skin of the target | refuse, as above | n/a |
| Target script is in the file but not in the game | confirm prompt says it will be overwritten: "over script 1360 (saved, but not in the game yet)?" | confirm prompt names it the same way; the blank appears in game after the next reboot |
| Target not in file yet | confirm prompt says it will be added; it appears in game after the next reboot (as a new number shaped by hand today) | n/a |
| Builder types `yes` | save into target file + in-game update, report, stop shaping | same |
| Builder types anything else | "cancelled", nothing written, stop shaping | same |
| Save fails (file error etc.) | report the error, nothing more, stop shaping | same |

### Confirm prompts and warnings

No searching for where a record is used or who owns copies: building happens on the test server,
where few players are online, and the real data is on live. In-game checks would prove nothing, so
the confirm prompt carries a clear warning instead (user decision).

Object reset, and object copy over an object that already exists:

```
Copy object 1350 (a long sword) over object 1360 (a rusty dagger)?
WARNING: every copy players own on live - worn, carried, rented or in a
vault - becomes the copied record at its owner's next login, once these
files are copied there. This cannot be undone in game.
Type 'yes' to confirm:
```

When the target has skins, a line after the warning names them: "Its skins change with it, players'
copies too: 1355, 1356"

(Reset: "Reset object 1350 (a long sword) to a blank gizmo?" and "becomes this blank record".)

Object copy to a number that does not exist yet:

```
Copy object 1350 (a long sword) to new object 1360? It appears in game
after the next reboot. Type 'yes' to confirm:
```

Mob, room and script reset or copy over an existing record get the short warning, since nothing of
theirs is saved on players, e.g. "Reset mob 2210 (a cave troll) to a blank golem? Mobs already in
the world change at once. Type 'yes' to confirm:". Wording is final in substance; the builder may
adjust line breaks. All messages stay within 78 columns.

### Log

On `yes` only (not on cancel), each command writes a `(GC)` line through
`mudlog(buf, BRF, MAX(LEVEL_GOD, GET_INVIS_LEV(ch)), TRUE)`, as `do_restyle` does: the syslog
file on the box, and live to imms with syslog on. E.g.

```
(GC) shape copy: obj 1350 -> 1360 by Name
(GC) shape reset: mob 2210 by Name
```

### Object version (field 22)

(User decisions, 12-18.) The version matters on live only: it is how live detects that an object
changed, so a player's saved copy refreshes at their next login once the files are copied there
(`refresh_object_to_prototype_version` rewrites its flags and affects and says "Your item, <name>,
has been updated."). All shaping happens on the test/builder port; gear there belongs to immortals
building and testing, who reload what they need, so whether test copies refresh does not matter.
Hand-editing world files is a last resort, not a case to design for.

So copy and reset bump only as far as live needs, read from live's files (game option `live_lib`):
if live has 1, the test port never needs more than 2, however many edits came between.

| Live | Version written | Prompt |
|---|---|---|
| `live_lib` empty | existing: one past this port's (`/22 b`); new number: 0 | "Live was not checked (gameoptions live_lib is empty); bumped to 4." / "...; version 0." |
| files unreadable | as above | "Live's files could not be read; bumped to 4." |
| not on live | 0 | "Not on live yet; no bump needed, version 0." |
| live 1, this port 2 | 2 | "Live has version 1, this has 2; no bump needed." |
| live 1, this port 1 or less | 2 | "Live has version 1; bumped to 2." |
| live 1, this port above 2 (e.g. 7) | 2 | "Live has version 1, this has 7; set to 2." |

A skin's version is always its base's, so copy cannot bump it; when live has the skin at that same
version, or the base has none, the prompt says to bump the base (`/22 b`) so live players' copies
refresh. Live's copies refresh only to a version they do not already hold. So when the base has none
(0 or off) and one bump would land on the number they hold, the prompt says to bump it twice: "Live's
copies of 1360 hold version 1, so 1350 needs version 2: bump it twice (/22 b, /22 b) so they
refresh." When live was not checked it says nothing more.

The editor never lowers the number (only bump or off, no typed numbers); copy and reset keep that.

## Approaches considered

1. **Reuse the editors (picked by the user).** Copy opens an editing session in `ch->temp`
   without showing the editor, loads the source with the normal `load_*`, points the session at
   the target, waits for `yes`, then runs the normal `replace_*` and `implement_*` and frees the
   session. Reset does the same with the editor's blank record (`new_mob`, `new_obj`,
   `new_room`, the blank script). This gives the existing backup, rights check, record format and
   in-game update for free.
2. **Copy the text in the files directly.** Find the source record in its file, rewrite the
   number, write it into the target file. Rejected: no in-game update (needs a reboot), and it
   would be a second piece of code that writes world files.

## How it works (approach 1)

Entry is `do_shape` (`shapemob.cpp`): before the type word is matched, a first word of
`copy`/`reset` routes to the new code.

Pointing a loaded session at the target means changing every field the editor ties to the
number it loaded. They differ per editor, and all must be switched or the save goes to the
source's file or updates the wrong prototype:

| Editor | file fields | rights | record number written | in-game update keyed on |
|---|---|---|---|---|
| object | `f_from`, `f_old` | `permission` | `number` | `basenum` (`real_object`) |
| mobile | `f_from`, `f_old` | `permission` | `number` | `proto->nr` (rnum) |
| room | `f_from`, `f_old` | `permission` | `number` | `room->number` (`real_room`) |
| script | `f_from`, `f_old` | `permission` | `number` | `index_pos` |

**Scripts read the running script (user decision).** `load_script` does not read the script
file: it checks the file exists, then copies the script from `script_table` in memory. Copy and
reset keep that, so a script copy takes exactly what `shape script` would load. For scripts every
"has a record" check in the rules table looks in memory (`find_script_by_number`), not in the
file: a script saved but not implemented copies as its running version, and one in the file but
not in the game until a reboot counts as missing. The one exception is the record being written by a
copy or a reset, which is looked up in the file too: a saved script is never called new, and can be reset.

`load_*` sets `permission` from the *loaded* zone; copy must recompute it for the target zone.
`load_*` turns a missing number into a blank record; copy and reset must detect that and refuse
(rules above) instead.

The waiting-for-`yes` state uses the existing shaping input route: while `ch->temp` is set and
the builder is in shaping position, the next line goes to `shape_center`. A new procedure state
for "confirm copy/reset" takes that line, acts on it, and frees the session either way, so the
builder never ends up stuck shaping.

Reset keeps the record's number. Everything else becomes the editor's blank record.

## Testing

- Unit tests (fixture world files) for every row of the rules table, for both commands and all
  four types where the row applies.
- A cross-zone copy lands in the target zone's file, not the source's, and the source file is
  unchanged byte for byte.
- Copy over an existing in-game number updates the in-game prototype; the source prototype is
  unchanged.
- Each test is mutation-checked (break the code it guards, see it fail).
- In-game check on a local test server (port 4071) for each type: copy, reset, cancel, refuse.

## Left to the builder

- Exact wording of the refusals and the success line (house style: short, type + number).
- Whether the hidden session is a flag on the existing structs or a small shared helper, as
  long as it reuses `load_*`, `replace_*` and `implement_*` rather than wrapping them.
- Help text for the two commands in the shaping help entry.
