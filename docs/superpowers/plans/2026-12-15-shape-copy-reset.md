# Shape copy and shape reset Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add `shape copy <type> <from> <to>` and `shape reset <type> <number>` for objects, mobs, rooms and scripts. Each asks yes/no, then writes exactly one record through the editors' existing save and in-game update.

**Architecture:** A new `src/shape_copy.cpp` holds both commands. `do_shape` routes a first word of `copy`/`reset` there. The command opens an ordinary editor session in `ch->temp` (the same struct `shape <type>` uses), loads the source with the editor's own `load_*`, or builds the blank record with its `new_*`. It then retargets the session at the target number and file and parks it in a new confirm procedure. `shape_center` sends the next line to `shape_copy_answer`, which saves with `replace_*`, updates the game with `implement_*`, logs and frees on `yes`, and frees on anything else. All the pending state lives in the session, so it's freed with it.

**Tech Stack:** C++17, 32-bit build, GoogleTest (`ageland_tests`, `src/CMakeLists.txt`), `make` (`src/Makefile`).

**Spec:** `docs/superpowers/specs/2026-12-15-shape-copy-reset-design.md`. Read it first: it holds the rules table, the exact warning texts and the version rule.

## Global Constraints

- Messages ≤ 78 columns; lines end `\n\r` like the rest of the editors.
- Words: `copy` matches any prefix of "copy". `reset` needs at least `re` (`r`, `ro` keep meaning room). Type words use `do_shape`'s existing prefix rules (`strncmp(word, "mobile"/"object"/"room"/"script", len)`).
- Types: object, mobile, room, script only. Zone, program, master_* → refused as unknown type.
- Rights on the **target** zone only. Below `LEVEL_GOD`: rooms only, with `shape`'s existing message "You are permitted to shape rooms only.\n\r".
- Never create a world file. Never touch the source record or any record other than the target.
- Object version: copy to a new number → 0. Copy over an existing object, and reset → `bumped_object_version(current)` (3→4, -3→4, 0→1).
- Scripts: existence checks and copy source use the running script (`find_script_by_number`, `load_script`), not the file.
- Log on `yes` only: `mudlog(buf, BRF, MAX(LEVEL_GOD, GET_INVIS_LEV(ch)), TRUE)`. Text: `(GC) shape copy: obj 1350 -> 1360 by Name` / `(GC) shape reset: mob 2210 by Name` (type words `obj`, `mob`, `room`, `script`).
- Format changed files only: `clang-format -i -style=WebKit <files>`. Never bare `make format`.
- Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and nothing else (no session/footer lines). No push, no PR.

## Review Focus

1. **Cross-zone copy writes the target's file.** `load_*` fills `f_from`/`f_old` from the *source* zone. A missed retarget silently overwrites the source file. Pinned in Task 3 (`CopyAcrossZonesWritesTheTargetFileOnly`, source file byte-identical).
2. **The in-game update hits the wrong prototype.** Each editor keys `implement_*` on a different field (obj `basenum`, mob `proto->nr`, room `room->number`, script `index_pos`/`number`). Pinned in Task 3 per type (`CopyOverExisting<Type>UpdatesTargetPrototypeOnly`).
3. **The builder gets stuck shaping**, after cancel, a failed save, or an answer of "y", "YES " or an empty line. Every path through `shape_copy_answer` must leave `ch->temp == nullptr` and the position restored. Pinned in Task 3 (`AnyAnswerButYesCancelsAndFrees`, `FailedSaveStillFrees`).
4. **A missing source turns into a blank copy.** `load_*` quietly builds a blank record for a missing number. Without the existence check first, `copy` writes a golem/gizmo over the target. Pinned in Task 2 (`RefusesMissingSource` per type).
5. **Shorthand collides with room.** `shape r 1350` and `shape ro 1350` must still shape room 1350, and `shape re ...` must be reset. Pinned in Task 2 (`RoomShorthandStillMeansRoom`).

---

### Task 1: Shared helpers (version bump, target rights, record exists)

**Files:**
- Modify: `src/shapeobj.cpp` (field 22 case, ~1246-1279; `load_object` rights, ~1586-1593)
- Modify: `src/shapemob.cpp` (`load_proto` rights, ~2003-2010)
- Modify: `src/shaperom.cpp` (`load_room` rights, ~1150-1153)
- Modify: `src/shapescript.cpp` (`load_script` rights, ~230-236)
- Modify: `src/protos.h`
- Create: `src/tests/shape_copy_tests.cpp`; add it to the test list in `src/CMakeLists.txt` (next to `tests/shape_section_tests.cpp`)

**Interfaces:**
- Produces (declared in `protos.h`):
  - `int bumped_object_version(int current);` returns `(current < 0 ? -current : current) + 1`. Field 22's `b` uses it, replacing its inline arithmetic.
  - `int shape_target_permission(const char_data* ch, int act, int vnum);` takes `act` as `SHAPE_OBJECTS`/`SHAPE_PROTOS`/`SHAPE_ROOMS`/`SHAPE_SCRIPTS`. It holds exactly the rights rule each `load_*` uses today (object/mob master idnums → 1, else `get_permission(vnum / 100, ch)`). Each `load_*` calls it instead of its inline copy, so the rule lives in one place.
  - `bool shape_record_exists(int act, int vnum);` For obj, mob and room it opens `SHAPE_*_DIR` for `vnum / 100` read-only and returns `find_obj(f, vnum) == vnum` (objects) or `find_mob(f, vnum) == vnum` (mobs and rooms, as their loaders do). It returns false if the file can't be opened. Scripts: `find_script_by_number(vnum) != -1`.
  - `bool shape_record_file_exists(int act, int vnum);` returns true if that type's file for `vnum / 100` opens.

- [ ] **Step 1: Write failing tests**

```cpp
TEST(ShapeCopyVersion, BumpGoesOnePastTheNumberOnOrOff)
{
    EXPECT_EQ(4, bumped_object_version(3));
    EXPECT_EQ(4, bumped_object_version(-3));
    EXPECT_EQ(1, bumped_object_version(0));
}
```

Plus `ShapeCopyExists.FindsRecordsInFixtureFiles`: a temp dir (pattern: `TemporaryDirectory` + `ScopedWorkingDirectory` in `tests/db_loader_tests.cpp`) holding `world/obj/13.obj` with records 1350 and 1352, and the same layout for mob and wld, with `#99999` sentinels. Expect `shape_record_exists(SHAPE_OBJECTS, 1350)` true, `1351` false, `1399` false. Expect `shape_record_file_exists(SHAPE_OBJECTS, 1450)` false (no `14.obj`). Write the fixture text in the format `write_object` / `write_room` / the mob writer produce.

- [ ] **Step 2: Run, verify it fails.** `scripts/rots-docker.sh test --gtest_filter='ShapeCopy*'` → link error / undefined `bumped_object_version`.
- [ ] **Step 3: Implement the four helpers.** Switch field 22 and the four `load_*` over to them.
- [ ] **Step 4: Run** `--gtest_filter='ShapeCopy*:DbLoader.Object*'` → PASS. The existing field-22 tests still pass.
- [ ] **Step 5: Mutation check.** Change `+ 1` to `+ 0`, watch the bump test fail, then revert.
- [ ] **Step 6: Commit** `feat(shaping): shared version bump, target rights and record-exists helpers`.

### Task 2: Command parsing and refusals

**Files:**
- Create: `src/shape_copy.cpp`; add it to `SRCS` in `src/Makefile` and to the server source list in `src/CMakeLists.txt` (next to `shapescript.cpp`)
- Modify: `src/shapemob.cpp` `do_shape` (~2717-2745): before the type match, if the first word is a prefix of "copy", call `shape_copy_command(ch, rest)` and return. If it's `re` or longer and a prefix of "reset", call `shape_reset_command(ch, rest)` and return.
- Modify: `src/protos.h`
- Test: `src/tests/shape_copy_tests.cpp`

**Interfaces:**
- Consumes: Task 1 helpers.
- Produces: `void shape_copy_command(char_data* ch, char* argument);` and `void shape_reset_command(char_data* ch, char* argument);`. `argument` is the text after the copy/reset word. In this task they only parse and refuse. A request that passes every check calls `shape_copy_start(ch, act, from, to)` / `shape_reset_start(ch, act, vnum)`, which are stubs until Task 3/4.

Refusal order and messages (one line each, ≤78 cols). Wording may be adjusted; the order may not:

1. `ch->temp` set → "You are already shaping something. Free it first.\n\r" (as `do_shape`).
2. Wrong argument count or non-numbers → "Usage: shape copy <obj|mob|room|script> <from> <to>\n\r" / "Usage: shape reset <obj|mob|room|script> <number>\n\r".
3. Unknown type, including zone and program → "Copy and reset work on obj, mob, room or script.\n\r".
4. Below `LEVEL_GOD` and type not room → "You are permitted to shape rooms only.\n\r".
5. Copy with `from == to` → "Source and target are the same.\n\r".
6. Copy where `!shape_record_exists(act, from)` → "There is no <type> <from>.\n\r". Reset where `!shape_record_exists(act, vnum)` → "There is no <type> <vnum> to reset.\n\r".
7. `!shape_record_file_exists(act, target)` → "There is no file for <type> <target>.\n\r".
8. `shape_target_permission(ch, act, target) == 0` → "You're not authorized to do this.\n\r" (`get_permission` adds its own warning line first; leave it).

- [ ] **Step 1: Write failing tests**, one per row above, each asserting the message and `builder.temp == nullptr`:
  `RefusesWhileShaping`, `RefusesBadUsage`, `RefusesZoneAndProgram`, `MortalBuilderRoomsOnly`, `RefusesSameNumber`, `RefusesMissingSource` (for each of obj, mob, room and script; the script fixture puts one script in `script_table` and checks a number that isn't there), `ResetRefusesMissingNumber`, `RefusesMissingTargetFile`, `RefusesTargetWithoutRights` (a `LEVEL_GOD` builder, with `zone_table` zone 14 owned by another idnum), and `RoomShorthandStillMeansRoom` (`do_shape("r 1350")` and `do_shape("ro 1350")` start a room session; `do_shape("re obj 1350")` reaches reset). Builder setup as in `ShapeCommand.RefusesAnUnknownWordLongerThanTheOldBuffer` (`tests/loader_editor_bounds_tests.cpp:818`).
- [ ] **Step 2: Run**, verify they fail.
- [ ] **Step 3: Implement** the parsing and refusals.
- [ ] **Step 4: Run**, verify PASS. Also run `ShapeCommand.*`, `ShapeSection*` and `LoaderEditor*`.
- [ ] **Step 5: Mutation-check** rows 6 and 8 (delete each check and watch its test fail), then revert.
- [ ] **Step 6: Commit** `feat(shaping): parse shape copy/reset and refuse bad requests`.

### Task 3: Copy (all four types), the confirm answer, and the log

**Files:**
- Modify: `src/shape_copy.cpp`, `src/protos.h` (add `inline constexpr int SHAPE_COPY_CONFIRM = 15;` and `SHAPE_RESET_CONFIRM = 16;` after `SHAPE_CURRENT`)
- Modify: `src/shapemob.cpp` `shape_center` (~3261): first, `if (shape_copy_pending(ch)) { shape_copy_answer(ch, argument); return; }`
- Test: `src/tests/shape_copy_tests.cpp`

**Interfaces:**
- Consumes: Task 1 and Task 2.
- Produces:
  - `void shape_copy_start(char_data* ch, int act, int from, int to);`
  - `bool shape_copy_pending(const char_data* ch);` returns true when `ch->temp` is one of the four types and its `procedure` is `SHAPE_COPY_CONFIRM` or `SHAPE_RESET_CONFIRM`.
  - `void shape_copy_answer(char_data* ch, char* argument);`
  - `static void shape_copy_free(char_data* ch);` calls the type's `free_proto`/`free_object`/`free_room`/`free_script`.

`shape_copy_start` steps:
1. `CREATE1` the type's session and set it up as `do_shape` does for that type (`act`, `flags = 0`, `procedure = SHAPE_EDIT`, `tmpstr`, mob `number = -1` and `SHAPE_SIMPLEMODE`). Don't set `PRF_DISPTEXT`.
2. Call the type's `load_*` with `"load <from>"`. On `< 0`, free and return.
3. Remember whether the target already exists: `bool existed = shape_record_exists(act, to)`.
4. Retarget, using the field table in the spec's "How it works":
   - all types: `f_from`/`f_old` = `SHAPE_*_DIR` / `SHAPE_*_BACKDIR` for `to / 100`, and `permission = shape_target_permission(ch, act, to)`.
   - obj: `number = basenum = to`. Version = `existed ? bumped_object_version(<target's version>) : 0`. Read the target's version from `obj_proto[real_object(to)]` when it's in game; otherwise use the source's file loader on `to`. *(Your call: the simplest correct read.)*
   - mob: `number = to`, `proto->nr = real_mobile(to)`.
   - room: `room->number = to`.
   - script: `number = to`, `index_pos = find_script_by_number(to)`.
5. `procedure = SHAPE_COPY_CONFIRM`, `position = shape_standup(ch, POSITION_SHAPING)`.
6. Send the prompt from the spec: the long WARNING for an object when `existed`, the "new object … after the next reboot" form when it isn't, and the short form for mob, room and script. Name both records by their short description (obj and mob), room name, or script name (`(no name)` if null). Read the target's name from its prototype, room or script while it's in game; when it isn't in game but is in the file, use the number alone.

`shape_copy_answer`: trim, then `str_cmp(answer, "yes") == 0`:
- yes → `replace_*`. If that returns `< 0`, say "Not copied.\n\r", free and return. Otherwise run `implement_*` only when the target is in game (obj `real_object(to) >= 0`, mob `proto->nr >= 0`, room `real_room(to) >= 0`, script `index_pos != -1`). Write the `(GC)` log line, send "Copied <type> <from> to <to>.\n\r" (plus " It appears in game after the next reboot." when it isn't in game), then free.
- anything else → "Copy cancelled.\n\r", free. Nothing written, nothing logged.

- [ ] **Step 1: Write failing tests** (fixture world in a temp dir; zone 13 and 14 files for each type; in-game prototype tables where a test needs the target in game):
  - `CopyObjectToNewNumberWritesTargetVersionZero`: 1350 (version 3) → 1452 (not in file). Afterward `14.obj` holds 1452 with 1350's text and version 0, and the reply says "after the next reboot".
  - `CopyOverExistingObjectBumpsTargetVersion`: target version 3 → file has 4; target version -3 → 4.
  - `CopyAcrossZonesWritesTheTargetFileOnly`: `13.obj` is byte-identical before and after, and `world/obj/oldobjs/14.obj` (the backup) exists.
  - `CopyOverExisting{Object,Mob,Room,Script}UpdatesTargetPrototypeOnly`: after `yes`, the in-game target has the source's short description/name and the source prototype is unchanged.
  - `CopyPromptShowsLongWarningForExistingObject` / `...ShortWarningForMob`: checks the exact spec lines and that every line is ≤ 78 columns.
  - `AnyAnswerButYesCancelsAndFrees`: for each of "no", "y", "", "yes please", the files are unchanged, `temp == nullptr`, the position is restored and nothing is logged. `"YES"` and `" yes "` count as yes.
  - `FailedSaveStillFrees`: make the target file read-only after the prompt, answer `yes`, and check "Not copied.", `temp == nullptr` and no log line.
  - `CopyLogsGCLineOnYesOnly`: capture stderr (pattern: `ScopedStderrRedirect`, `tests/db_loader_tests.cpp:198`) and expect `(GC) shape copy: obj 1350 -> 1452 by Builder`.
  - `ScriptCopyUsesTheRunningScript`: `script_table` holds script 1350 with different rows from the file, and the copy writes the in-memory rows.
- [ ] **Step 2: Run**, verify they fail.
- [ ] **Step 3: Implement** `shape_copy_start`, `shape_copy_pending`, `shape_copy_answer` and the `shape_center` hook.
- [ ] **Step 4: Run** `--gtest_filter='ShapeCopy*:ShapeCommand.*:DbLoader.Object*'` → PASS.
- [ ] **Step 5: Mutation-check** these three: skip the `f_from` retarget (the cross-zone test must fail), skip the mob `proto->nr` retarget (mob prototype test fails), and skip the version bump (bump test fails). Revert each.
- [ ] **Step 6: Commit** `feat(shaping): shape copy writes one record after a yes`.

### Task 4: Reset (all four types)

**Files:**
- Modify: `src/shape_copy.cpp`, `src/shapescript.cpp` (pull the blank-script block in `load_script`, ~136-165, out into `void new_script(char_data* ch, int number)` and have `load_script` call it)
- Test: `src/tests/shape_copy_tests.cpp`

**Interfaces:**
- Consumes: Task 3's `shape_copy_answer` (now branching on `SHAPE_RESET_CONFIRM`), `shape_copy_free`, the helpers.
- Produces: `void shape_reset_start(char_data* ch, int act, int vnum);`, and `void new_script(char_data* ch, int number);` declared in `protos.h`.

`shape_reset_start`: set up the session as in Task 3 step 1. Read the current record's name and object version (load it with `load_*`, keep the name and version, then release the loaded record the way the type's free does, without freeing the session). Then build the blank record: `new_obj(ch)` and set `number = basenum = vnum`, version `bumped_object_version(old)`; `new_mob(ch)` and set `number = vnum`, `proto->nr = real_mobile(vnum)`; `new_room(ch, vnum)`; `new_script(ch, vnum)` and set `index_pos = find_script_by_number(vnum)`. Set `SHAPE_*_LOADED`, the file fields and permission as in Task 3, `procedure = SHAPE_RESET_CONFIRM`, and send the spec's reset prompt ("to a blank gizmo/golem/room/script"). On yes: the same save, update and free path as copy, with the log `(GC) shape reset: <type> <vnum> by <Name>` and "Reset <type> <vnum>.\n\r". On anything else: "Reset cancelled.\n\r".

*(Your call: whether "release the loaded record but keep the session" reuses the free code by splitting each `free_*` into "release record" and "release session", or simply frees the whole session and creates a fresh one. Pick the one that adds less code; don't copy the free logic.)*

- [ ] **Step 1: Write failing tests:** `ResetObjectWritesGizmoAndBumpsVersion` (3→4 in the file, short description "gizmo"), `ResetMobWritesGolem`, `ResetRoomWritesBlankRoomWithNoExits`, `ResetScriptWritesBlankScript`, `ResetUpdatesInGamePrototype`, `ResetCancelLeavesFileUnchanged`, `ResetLogsGCLineOnYesOnly`, `ResetPromptShowsLongWarningForObject`. Also add `LoadScriptOfMissingNumberStillBuildsBlank`, which pins the extracted `new_script` against `load_script`'s old behaviour.
- [ ] **Step 2: Run**, verify they fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `--gtest_filter='ShapeCopy*'` and then the full suite (`scripts/rots-docker.sh test`) → PASS.
- [ ] **Step 5: Mutation-check**: drop the version bump in reset, and drop the `index_pos` lookup. Revert each.
- [ ] **Step 6: Commit** `feat(shaping): shape reset writes the blank record after a yes`.

### Task 5: Help text and in-game check

**Files:**
- Modify: `lib/text/shap_tbl`, the `SHAPE` entry (~line 83). Add both commands, the shorthand note (`re` minimum), the warning about players' copies and the version bump, and "zones are not supported". Wrap at 78 columns.

- [ ] **Step 1: Edit the help entry.** Check it with `help shape` on the test server.
- [ ] **Step 2: Build** `make all` in `src` (after `make clean`, since `protos.h` changed) → no errors or warnings in the new code.
- [ ] **Step 3: In-game check on port 4071** with a local world copy and an imm with `invis 100`. Follow the boot recipe in memory (`index_test_recipes_and_reference.md`). For each of obj, mob, room and script: copy to a new number, copy over an existing one, reset, cancel once, and one refusal (no rights / missing source). For each, check the file record, the in-game prototype (`stat`), and the `(GC)` line in the syslog. For an object with a player copy saved at an older version: reset, log the player in, and see "Your item, gizmo, has been updated." Stop the server afterwards.
- [ ] **Step 4: Commit** `docs(shaping): help for shape copy and shape reset`.
