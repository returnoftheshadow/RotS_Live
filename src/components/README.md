# Component builds and migration decisions

To find what each component is for and what to reuse, read [the catalogue](CATALOG.md).

The server still has five transitional object libraries. Each owns complete translation
units, any source fragments included as text, legacy headers and server-only tests.
The portable libraries listed in `standalone.txt` build independently. Within Layer 0
`json` depends on `outcome`, only boot options depend on JSON, and only the color palette
and typed commands depend on text formatting.

### `json` (Layer 0)

Reads and writes the restricted JSON subset the server's own files use: objects, arrays, strings,
booleans, and base-10 integers (no `null` and no floating point). It also provides the shared text
functions for escaping, quoting, and integer formatting. **Offers:** `JsonReader` (callback reader),
whose `read_into` puts the next value in a variable of any type it can parse, and the `json_text.h`
functions. **Depends on:** `outcome` and the standard library.
**Does not:** build document trees or preserve source formatting (`persistence_codec`), know any
file's fields or limits (each format's codec), or touch files (`storage_fs` and the boot-options
host).

## Phase 0 — build and deployment checks

The three executables and the unit suite reuse production objects. Only the banker
translation unit needs a second build with `TESTING`. The tests still compile their own
harness and tool adapters and wrap random and socket calls. The 32-bit build keeps
unsigned char and strict aliasing. Set `ROTS_SUPPRESS_TEST_WARNINGS=OFF` to expose
legacy warnings and reject ignored results in shared objects as well as test sources.

* Forbidden dependencies are checked with three symbol scans. One scan of `ageland`
  forbids the names in `src/cmake/server_symbols.cmake`: the harness, the tool and the
  new storage. CI runs it on the GNU Make build too. A probe
  program that holds a refused name shows that the scan finds one. The other two check the harness
  and the tool against one another. Each requires a known symbol to detect a stripped
  executable. CMake also checks source paths in the link closure at configure time.
* `rotstool` links only component libraries. Its build stops if a server library enters
  the link, and a symbol check covers the finished program.
* GNU Make includes named `component.mk` fragments explicitly. A wildcard could pick
  up obsolete fragments left on an incrementally updated host. Revert refreshes nested
  object timestamps while skipping both backup trees and symbolic links.
* GNU Make puts every component object in one archive, `src/libcomponents.a`, and links the older
  server code's objects directly. As in the CMake build, component code the server never calls
  stays out of `ageland`.

## Before moving code in any migration phase

1. List the behaviors touched by the move, including caller-visible results,
   side effects, saved bytes, boundary cases, and failures. Map each behavior
   to a test that exercises the current implementation.
2. Add missing characterization tests **before the first production change**.
   Use unit tests for isolated behavior and integration scenarios for behavior
   that needs a running server. Run them against the original code and record
   the base revision, test commands, and passing results in the phase PR.
   If a behavior cannot be exercised yet, build the necessary fixture or test
   harness before moving that code.
3. Run the same assertions after extraction and through updated callers.
   Keep coverage when moving tests to independent component suites. Resolve
   differences before proceeding. Put intentional behavior changes in separate
   work with explicit expectations for both versions.

## Independent component tests

Every entry in `src/components/standalone.txt` has one GoogleTest object library per
build, `rots_<name>_test_objects`. The 32-bit build links those objects directly into
both `rots_<name>_tests` and `ageland_tests`. This keeps the test registrations even
when no symbol refers to them. The server's default CTest run discovers them once in
`ageland_tests`. Existing filters and ASan selection continue to use `bin/tests`.

Inside the configured 32-bit development environment, use

```sh
cmake --build build --target check_boot_options
cmake --build build --target check_components --parallel 4
```

The first command builds and runs just the boot options suite. The second does the
same for every component. The runners use the component and its declared
dependencies without the legacy server objects. For a native 64-bit build, see
the independent configuration example below. Only the selected top-level component
runs tests in that configuration. The net suite keeps its own socket initialization.

## Phase 1 — ownership and dependency checks

The five `legacy_*.cmake` declarations replace the single shared server object list.
The account implementation includes six files as text. They have an owner but do
not produce separate objects. Declared dependencies must form an acyclic graph.
All five groups still have more than five dependencies, partly because common game
headers include platform, list, flag, clock and color types. These groups are a
migration inventory. A group with many inherited dependencies is a poor template
for a new standalone library.

The graph checker reads `components.txt`, `compile_commands.json`, GNU Make compiler
depfiles and GNU `nm` output. It includes one compile probe per public header, so
header-only code is checked too. The measurements count distinct source-to-header
or source-to-symbol dependencies across boundaries. Transitive includes count.
Compiler-generated symbols vary with the toolchain, so CI measures them on the
Ubuntu 22.04 development image. Git compares baseline contents on the checkout
runner, where the base commit is available.

The initial inventory had 1,522 legacy exceptions. After Layer 0 it had 1,470. It fell to
1,299 when `legacy_olc_authoring` declared the game and session groups it edits through, and
`professions.h` belongs to the group that owns `structs.h`, which includes it.
The remaining entries describe specific debt, including upward references in the
old gameplay cycle. This check cannot prove runtime independence or see calls
made only through function pointers. A new or changed standalone edge needs a
declaration and always fails the check. Only legacy-to-legacy exceptions can have
a baseline.

### Recording a new link between server files

The server's own files are divided into the five legacy groups. When a change
makes a file use a header or function of another group that its group does not
declare as a dependency, record the link in the group's file under
`src/components/baselines/`, with a short reason after ` # `:

```text
act_comm.cpp -> legacy_session_and_transport include comm.h # sends the message to other players
```

CI fails on a link that is not recorded, and its log shows each missing line and
the file it belongs in. One new `#include` can need several lines, because the
headers it brings in count too. Insert the lines in sorted order, which makes
duplicates and merge conflicts rarer, and replace `<reason>`. You do not need a
local build for this. With a 32-bit build from the development image, this command
adds them all with one reason:

```sh
python3 scripts/component_graph.py build --update --reason "<reason>"
```

CI also fails on a new line without a reason, and when a reason is deleted. Lines
that never had one may stay without. A recorded link that no longer exists, or
is recorded twice, gives a warning; delete the line that is not needed.

### Adding a standalone component

List the component directory once in `src/components/standalone.txt` after its
dependencies. The server and native CI jobs read the same list. Give it one row in
[the catalogue](CATALOG.md). Its sentence starts with "Decides" and names the design decision
the component hides. Add the component's `component.mk` to `src/Makefile`. In the component's CMake project, declare `LAYER`
(0 through 5), `TESTS`, and `SOURCES` for compiled libraries. Use `PUBLIC_DEPENDS`
for dependencies required by public headers and `PRIVATE_DEPENDS` for implementation
details. Header-only components can only export public requirements.

CMake checks the direction of each dependency whenever it configures a build.
The server graph checks headers inherited through public requirements and still
requires direct declarations for symbol references. Registering a library gives
it an independent test target. Put tests that need the live server's types or
linker wrappers in the owning legacy component instead.

### Moving existing exceptions

When a refactor changes a recorded link, for example by renaming a file, the
changed line counts as new and needs a reason. To keep lines without a reason,
pair each old line with its replacement instead: change the baselines, stage any
file moves and add one line per replacement to
`src/components/migrations/<base-sha>.txt`. Use the full 40-digit target commit
ID. Write each link without its reason, after its component name without the
`.txt` suffix. For example,

```text
session old.cpp -> storage include disk.h => session new.cpp -> storage include disk.h
session reader.cpp -> storage symbol _Z4readi => session reader.cpp -> storage symbol _Z4readl
session writer.cpp -> storage include disk.h => output writer.cpp -> storage include disk.h
```

Each mapping consumes a distinct deletion and addition. Git must detect source
and header renames. Parameter changes must keep the qualified C++ function name
as reported by `c++filt`. When a legacy group is split, each new group must take
its callers and providers from one existing group. Remove retired baseline files.
Previously internal edges exposed by a split need a declared dependency or
further extraction.

Review each pair for semantic equivalence, especially overloads. Check the
migration with `python3 scripts/component_graph.py --base <base-sha>`. If the
target advances before merge, verify the pairs against the new base and rename
the migration file accordingly. Old files grant no future allowances. CI still
checks actual dependencies against the complete current inventory.

## Layer 0 — compatibility decisions

| Area | Decision and reconciliation |
| --- | --- |
| Build | Concrete implementations are static libraries. The value types, logger contracts and intrusive lists use interface targets to avoid empty archives. Each leaf declares its tests once for native and server builds. |
| JSON and options | Readers borrow bounded input and reject temporary strings. Signed 64-bit parsing handles options and skipped values. Existing `parse_long` consumers retain platform width and cursor behavior. Integer conversion avoids a temporary string. Decoded strings, callbacks, warning lists and growing output can still allocate. The host owns disk replacement, running and pending snapshots, diagnostics and the staff command. The schema says which options wait for a reboot; the host applies the others at once. As a safety exception, a read failure or unknown file status now blocks replacement. A missing file and clean EOF on an empty file still permit edits. |
| Outcomes, diagnostics and IDs | The options host uses a typed write result and sends diagnostics to the server log, which may write them later on its own thread. Immortal notices stay in the game. Fixture room numbers are typed through parsing and unwrapped when stored. Allocation of connection and persistent IDs, changes to saved fields and migration of entity layouts belong to the transport and repository work. |
| Text, flags and lists | Existing decimal and ordinal wording, quote handling, fill words and flag punctuation are preserved. The English cardinal formatter is opt-in because existing callers expect digits. The deployed 32-bit ordinal overflow behavior is explicit. The game owns its cached time strings. The pointer-bearing object flags and existing singly linked entity layout stay in the host. Separate hooks support doubly linked membership without changing saved layouts. |
| Clocks and dice | The entry points supply the clock and seed source. The heartbeat samples steady time every pass and wall time every fourth pass. Both server variants use real time by default. The legacy random adapter preserves the process stream, draw counts, double scaling and linker interception. The seeded generator owns its own state. Wide interval arithmetic avoids signed overflow and a possible zero divisor. The production adapter still consumes a single draw and retains the range limits of `rand()`. |
| Color | Rendering uses caller-provided storage. Protocol capability negotiation, player choices and the legacy return-buffer lifetime stay with the host. |
| Network | The host writes its marker only for a bind failure. Listener setup closes a socket that fails `listen`, and the host reports the original error and exits with status 1. A linker-injected failure covers both the adapter and the host exit. POSIX retains address reuse. Winsock requests exclusive binding to prevent a second listener on the same port. |

The host's shared `game_boot_options` adapter is transitional. When the server
and harness acquire a session owner, move the mutable snapshots there and pass
the adapter to the bank, staff command and reboot scheduler. The portable rules
remain stateless. The heartbeat accepts a clock early so its wall and steady
read cadence can be tested. Both entry points still supply real time.

## Persistence regression tests

Before changing a persistence format, run the aggregate suite with
`--gtest_filter=ObjectsJson.*:CharacterJson.*:ExploitsJson.*:PlayerFinalize.*:LoadZones.*:DbLoader.ShopFixture*:DbLoader.FreadString*`.
In particular, a failed save result can mean that publication already succeeded and
cleanup failed. The legacy world string reader can exit with status zero on malformed
input. Its regression test checks the diagnostic as well as the exit status.

[World input verification](../../tests/fixtures/persistence/README.md) describes
the fixed samples and how to check an offline world without editing it.

### Phase 3 handoff

1. **Persistence foundations.** Keep the existing writer for each format while
   the new codec reads the same bytes and writes only to a scratch destination.
   Preserve raw source spans for untouched fields, comments and separators.
   Test byte-identical round trips, single-field edit boundaries and field-by-field
   parity with the legacy loader across the offline snapshot. Record any accepted
   departures by path and reason, and reject growth in that list.
2. **Offline tool extraction.** Switch each format's callers together to the
   verified writer behind the storage interface. Keep one active writer per
   format and roll back by selecting the previous writer. Remove the server loop
   and network dependencies from `rotstool` and check the linked symbols.

These stages divide the work within Phase 3. The full phase still requires both
persistence parity and an independently linked offline tool.

### Phase 3A — persistence foundations

The first of six changes adds three libraries. The game, harness and offline
tool keep their existing writers until each format has passed the checks above.

* `persistence_dto` owns values shared between readers and writers. It uses
  fixed-width fields and owning strings, with signed legacy exploit references
  separate from newly assigned IDs. World documents own the original bytes and
  use offsets so moving a document leaves its record locations valid.
  Board posts keep their numbers and timestamps. The board keeps its last
  allocated number even after the newest post is removed. Mail keeps both
  original names when persistent identities are unavailable.
* `storage_ports` names operations per aggregate. A vault belongs to the
  normalized account name and side. Addressing it by email could create two
  balances for one account. A world document key retains the index entry
  because named files like `guildmasters.mob` have no numeric zone key.
  Import legacy mail by normalized delivery name, preserving oldest-first order.
  Resolve identity before switching to ID-based delivery. For a level and stat
  gain in one batch, pass all events to `ExploitLogStore::append` once per
  character, newest first. Prepend them to prior history in that order.
* `storage_fs` provides the filesystem transaction coordinator and atomic file
  store for the format adapters. Pass an existing physical absolute root.
  The host must control the tree exclusively during inspection, recovery
  and commit. Path checks reject symbolic links but cannot defend against a
  process concurrently replacing a directory. Use portable relative keys and
  trusted parent directories with private inherited access for sensitive data.

#### Writing files

A guard owns staged bytes until commit. Dropping it before commit makes no
changes. A failed stage invalidates the batch, including a second write or
erase of the same key, or a key in a folder whose name differs only in case
from that of another key's folder. To archive a record, stage its bytes at a distinct
destination with `create_only`, then `stage_erase` the original in the same
batch. An existing archive or missing original prevents publication. Erasing
moves the original to the reservation until every publication succeeds.

Parents must exist unless the write opts into `create_parents`. Commit creates
private parents during preparation. Failed batches remove only newly created,
empty directories in reverse order. A pending reservation blocks reuse of
its missing target as a parent. Readers can use `list(directory)` for sorted
immediate children, excluding reservations. Empty input selects the root.
An invalid entry or incomplete scan fails the whole listing. `survey(directory)`
instead returns every entry with its kind, reservations and refused names
included, for a caller that reports what it cannot use.

Published files default to owner read/write (0600) on mode-based filesystems.
Use `FileAccess::PRESERVE` for existing world files (ordinary access bits only,
0600 for new files) or `GROUP_READ_WRITE` for 0660. Provision shared parents
separately. Private staging directories retain inherited setgid where supported.
Replacement and copy-based rollback cannot guarantee arbitrary ownership,
group or ACL preservation. Configure and verify host access controls, including
Windows inheritance, before adopting a writer.

#### Recovery and durability

Each destination reserves a sibling `.rots-txn-<name>` directory. At startup,
before enabling writes, the host should call `inspect_recovery(directory)` for
each managed directory and check the result. Use `list` to descend into child
directories. Keep the returned keys private. Diagnostics use operation names,
one-based batch positions and error categories with numeric codes when
available. File paths can include account email addresses.

* Inspect the target and other members of any interrupted batch first.
  An empty reservation can follow publication or failed rollback. After
  reconciliation, `release_empty_reservation(target)` removes only an empty
  directory. It checks the current state even after a previous inspection.
* Retain any `old`, `new` or unexpected contents for manual review. A crash
  can leave a partial copy. Verify against known good data before restoring
  or retiring those files. Never infer a batch decision from one directory.

Each rename is atomic. Multiple renames may be visible in sequence.
On publication failure the store attempts to undo earlier changes in reverse
order. A crash can interrupt that sequence. Closing the stream does not
synchronize file data or directory entries to stable storage. **Even a successful single-file save
can be lost or damaged on power failure.** There is no durable transaction
journal or automatic replay.

| Commit outcome | Caller action |
| --- | --- |
| Success | All writes and erases published. |
| `COMMITTED_CLEANUP_FAILED` | All writes and erases published. Inspect retained scratch files and avoid replay. |
| `RECOVERY_REQUIRED` | Stop writes. Inspect the targets and retained directories. An `old` file holds the original when restoration failed. A failed removal can leave a newly created target with no original. |
| `CLEANUP_FAILED` | No file change remains published. Inspect retained scratch files and newly created parents before retrying. |
| Other first-commit failure | No file change remains published. Correct the cause before starting a new batch. |

The portable checks apply on every platform. Decide and test the required
durability and restart guarantees before using the store in production.

The records define the shared fields for this stage. Format-specific fields,
codecs and concrete aggregate adapters must land together with parity tests
before a caller switch. Player formats and ID allocation follow in 3B, world
codecs and compilation in 3C, account and character services in 3D, operational
stores in 3E and independent offline tools in 3F.

## Copied and conflicting functions

Two CI checks keep each function in one home. [The catalogue](CATALOG.md) lists the homes.

**Copied functions.** `scripts/copied_functions.py` reads all C++ under `src/` except `tests`
folders and fails when a function's body repeats one in another file. It ignores comments and the
names of parameters and locals, and passes over bodies shorter than 10 tokens. It finds copied
code, not the same rule written differently. It needs only Python, so run it anywhere:

```sh
python3 scripts/copied_functions.py
```

`copied_functions.txt` records the copies that existed when the check was added, one function per
line after its group's fingerprint, and may only shrink. Use the existing function instead of
recording a new copy. After you remove, move or edit a recorded copy, run
`python3 scripts/copied_functions.py --update` and review the diff. With
`--base <full-commit-sha>` the script also checks the file against that commit, as CI does. A
recorded copy may move, or all copies may change alike, but not both in one pull request.

**Conflicting inline functions.** `scripts/inline_functions.py` fails when two object files define
one inline function with different bodies. An ordinary function with the inline one's name counts
too. The linker keeps one of them without a warning, so behaviour would depend on what is linked
and in which order. Run it in the 32-bit environment, on a build whose libraries are not optimized,
because optimizing changes the code it compares. Only the libraries compile again:

```sh
cmake -S src -B build -DROTS_LIBRARY_OPTIMIZATION=-O0
cmake --build build
python3 scripts/inline_functions.py build
cmake -S src -B build -DROTS_LIBRARY_OPTIMIZATION=-O2
```

It compares the compiled code of every production object. Where the code differs, it reports a
conflict if the source lines differ or the code refers to different names. It can miss two
versions compiled from the same source line, such as one header under two macro settings, that
differ only in a constant, a string or the layout of a struct. The same goes for a template that
differs only because two files give one class name to different types. The fix is one definition in
one header, or an anonymous namespace for a helper private to one file.
`KNOWN_DIFFERENCES` in the script names temporary exceptions, and the check fails once an entry is
no longer needed.

## Optimization

The server build compiles the component libraries with `-O2` and the older server code without
optimization. The older code still has places that can write past a buffer, and with optimization
Ubuntu's compiler makes such a write stop the server. Those places need checking first.

- CMake sets this in `ROTS_LIBRARY_OPTIMIZATION`, and `src/Makefile` in `ROTS_LIBRARY_CXXFLAGS`.
  `makefile_parity.py` compares the option used for every source file, so change both together.
- To step through a library in a debugger, configure with `-DROTS_LIBRARY_OPTIMIZATION=-O0`, or run
  `make -C src clean all CXXFLAGS="-g -O0"`.
- Code in a library's headers is compiled into the files that include it, with their setting.
- A new library needs nothing extra: `rots_leaf` and its `component.mk` include it.

## Verification and maintenance

From the repository root, using the 32-bit Linux development environment and a
fresh build directory, run

```sh
make configure CMAKE_CONFIGURE_ARGS="-DCMAKE_CXX_COMPILER=g++ -DROTS_SUPPRESS_TEST_WARNINGS=OFF"
make test
python3 scripts/component_build_tests.py
python3 scripts/world_corpus_tests.py
python3 scripts/makefile_parity.py build
python3 scripts/component_graph.py build
python3 scripts/copied_functions_tests.py
python3 scripts/copied_functions.py
python3 scripts/inline_functions_tests.py
```

Then check the inline functions as described above.

Run the separate deployment build on a disposable source copy with
`make -C src clean`, `make -C src all -j2` and `make -C src clean`.
To verify a native library independently, substitute its directory name for
`boot_options` in the following commands.

```sh
cmake -S src/boot_options -B build-native/boot_options
cmake --build build-native/boot_options
(cd build-native/boot_options && ctest --output-on-failure)
```

When removing legacy edges, inspect the reported differences, run
`python3 scripts/component_graph.py build --update` in the same image and review
the baseline diff. `--update` deletes the lines of links that are gone and keeps
the reasons on the others. If there are new links, it changes nothing until you
pass `--reason`. See "Recording a new link between server files" above.
`python3 scripts/component_graph.py --base <full-commit-sha>` checks that each line
added since that commit has a reason or a migration, and that no reason was
deleted. A link covered by a migration may lose its reason. Standalone (Tier A),
manifest, ownership, symlink and migration errors always fail.
A new source in an existing library needs its CMake declaration and Make fragment
updated together. Keep its public headers under `include/rots/<component>/`.

### Phase 3B — player saves on scratch storage

For an offline conversion, use `storage_fs::plan_player_import` through
`rotstool players import` (see the [operator guide](../../docs/rotstool.md)). It writes the
game's own folders and holds damaged characters out one by one. `migrate_players`
below takes all or nothing. It also writes the record of the highest player ID. After
`rotstool players import`, carry that file over by hand, as the guide says.

The server still owns all live writes. `persistence_codec` reads account,
character, equipment, vault and exploit JSON. `LegacyMigrationAdapter`, in
`legacy_player_codec`, reads version 1 player **text** and the little-endian 32-bit
inventory and exploit formats. It never serializes a server struct. The parity tests
compare results with the server's text loader and current serializers.

#### Snapshot and rollback

Pass `migrate_players` a complete, trusted export of logical lib-relative keys
and file contents, plus an `AtomicFileStore` rooted in an empty private scratch
directory. Use a host that can store the original names. Windows cannot store a
name it reserves, so there an export with one is refused as a whole. Keep the
export, original saves, account credentials and diagnostic manifests private.
The importer holds the export and staged outputs in memory.

* Accept bucketed `accounts/<bucket>/<email>/account.json` or a legacy flat
  account record. Resolve characters only through a unique roster. A link
  cannot grant ownership. Native assets take their expected filenames, with
  validated relative subdirectories allowed for inventory. Legacy inputs use
  `players`, `plrobjs` and `exploits`. A single versioned player filename takes
  precedence over a stale flat file. The filename's indexed player ID must
  agree with the record. The original snapshot keeps the stale copy.
  Conflicting versions, unmatched files and ambiguous owners stop the import.
  Pass a `MigrationIssue` pointer to `migrate_players` to get the rejection reason
  and one-based position in the original export. A missing character points
  to the referring account. Position zero means no specific input. A destination
  failure returns a storage error and clears the input diagnostic. Reconcile all
  unclaimed files, including archived deletions in `players/ZZZ`, before import.
* Use the game's folders: `accounts/<bucket>/<email>/account.json`, with
  `<character>.<asset>.json` and `vault_<side>.json` beside it. Normalize using
  legacy ASCII case rules. Percent signs are literal. Email keys take at most 100
  bytes, character keys at most 20 before suffixes. Allow room for the root,
  suffixes and reservation directories in host path limits.
* Read gear where the account's `object_path` says, which can be a subfolder of the
  account's folder. Save it at the usual path, and update the account and remove the
  old file in the same batch. The server does the same, and it also resets the path on
  every account write without moving the file, so gear left in a subfolder gets lost.
* The game accepts names that Windows reserves, such as `aux` or
  `con.smith@example.com`. Open the store with `KeyRules::GAME_FOLDERS` to accept
  them. Windows itself still refuses them. The default, `KeyRules::PORTABLE`,
  refuses them everywhere.
* Validate all inputs and publish create-only in one batch. Migration sidecars
  are opaque backups. Identical completed reruns are safe. Any incomplete or
  mixed destination requires inspection. Keep the old writer and original
  files for rollback. An operator can discard a verified isolated scratch copy
  and repeat with an empty root. Never replay over a used tree.
* The old player loader limits names to 12 bytes. Import requires the resulting
  identity to agree with the supplied roster. Retired text fields such as
  `bank_gold`, passwords and host strings stay in the original snapshot.
  Unnamed player and preference bits stay in that original too, following the
  server's conversion policy. Unmapped affect bits block import because the
  server requires each affect to survive intact. Import also rejects colors
  when JSON would reconstruct a different legacy palette. Unknown binary enchantments
  follow the legacy reader's omission rule.
  Converted binary inventory uses schema 1 so first login can infer enchants.
  Vault item values retain 32 bits. Carried and follower gear still has to fit
  the 16-bit inventory slots. Reject section markers, empty alias commands and
  out-of-range balances, times, experience and signed masks before publication.
  Plain signed fields use the original 32-bit server range on every host.
  Player IDs and typed player references follow the contract below.
  Absent legacy equipment and history receive the old empty defaults.

#### Identity and editing contracts

The game and the libraries record the highest player ID ever used in the same
file, `misc/highest_player_id`: one decimal number from 1 to 2147483646, and a
newline. The server uses `player_id_record`, and the libraries `PlayerIdCounter`.

Migration rejects duplicate and zero player IDs. It fills the record with the
highest of every imported player, owner, loader and positive exploit reference,
and of the export's own record when it has one. A damaged record in the export
refuses the import, and so does any ID above 2147483646. Negative historical codes
remain signed. There is no way to recover missing high bits in a 16-bit exploit.
Include the server's `misc/highest_player_id` in the export. Without it, the IDs of
deleted characters are unknown and can be given out again.

`PlayerIdCounter::allocate` records an ID before returning it, so it continues
from there after a restart. It refuses a missing or damaged record, an unfinished
write beside the record, and exhaustion. Gaps are safe. The Phase 3A power-loss
limits still apply. To keep every ID unique:

* **Raise the record at boot.** After a restore it can be behind the files.
  1. Call `highest()` first, because `raise_to` replaces a missing or damaged record.
  2. Call `find_used_player_ids`. Report `too_high`, and a search that is not `complete`.
  3. If there was no good record and the search is not `complete`, leave the record
     alone and create no characters until an operator has looked.
  4. Otherwise pass the search's `highest` to `raise_to`. Create no characters if that
     fails.
* **Know what the search misses.** It does not read `legacy_archive/`, the players that
  other files refer to, folders in `players/` and `unclaimed/` that the game does not
  use, or a character file in a subfolder of an account's folder that the account's
  record does not name. None of these makes it incomplete. A missing `accounts/`,
  `players/` or `unclaimed/` counts as an empty one, so a host that expects players must
  check for them first. Call it again, and `raise_to`, after putting back a character
  file while the host runs.
* **Never restore an older record, and never delete it.** Only the record knows
  the ID of an erased character. `raise_to` creates a missing record and replaces
  a damaged one with a warning, but the IDs of erased characters are then lost and
  can be given out again. So when the record is missing or damaged, first look for its
  newest good copy.
* **Do not allocate from multiple copies of a tree.**
* **Run the game and the libraries as the same system user.** The libraries create
  the record for its owner only, and keep the permissions of one that exists.

A crash during a write leaves `misc/.rots-txn-highest_player_id`, and `allocate`
returns `RECOVERY_REQUIRED` until it is gone. To recover:

1. Stop every program that uses the tree.
2. Compare the record with the files `old` and `new` in that folder. Any of them can
   be missing or cut short.
3. Put the highest of those numbers in the record. Never keep a lower one: a higher
   number only leaves a gap, and a lower one can give an ID out twice.
4. Delete the folder. `release_empty_reservation` does that only when it is empty.

Use `PlayerFiles` under the coordinator's exclusive access contract from read
through commit. The host owns the unique account and character indexes, roster
changes and assignment of issued IDs. The adapter refuses to save a player ID
above 2147483647, the highest the server can hold, in any record. It does not load
a character with such an ID of its own or its owner's, or gear that names such a
loader. A rename checks the character's own record but moves its gear, history and
backup unchecked, and an archive copies every file as it is. The adapter does not
check that an ID was given out. ID 2147483647 itself can be saved, but not
recorded or imported, because no ID can follow it. `find_used_player_ids` reports
it as `too_high`.
Save a new character before its inventory or history in the same batch.
An ordinary read sees only committed data. A character cannot be created over
leftover equipment, history or migration files, or an unfinished write of any of its
files. Appends check every victim reference in the merged history. Keys identify the
account and character name.
Before reusing a name, the host must cancel pending saves for the old character
or verify the expected persistent ID under exclusive access before staging.
Deletion includes all four files. Archives use
`archive/<player-id>/` followed by the file's usual path. Reusing a
name with a new ID keeps both archives. Repeating the same archive key fails.

`persistence_codec` reads JSON through `json::JsonReader`, which decides the grammar. It adds a
document tree that records where each value sits in the source, and an editor that changes a
document in place. While building the tree it also refuses repeated keys, leading zeros and
values more than 48 levels below the root object.

An unchanged decoded JSON record returns its original bytes. For local edits,
keep `source_json` and child source tokens intact. They retain unknown fields,
spelling and separators within the original document. A change to account
preferences preserves flags outside the shared mask. Editing a color can make
its previously inferred ANSI fallback explicit. A move that pushes a retained
extension beyond the depth limit fails before publication. Fresh records and items
transferred to another document use the typed schema. Cross-document extension
migration needs a separate policy before switching gameplay writers. The JSON
grammar matches the project's integer, boolean, string, array and object subset.
Unknown integers must fit signed 64 bits. Typed player IDs retain all 64 bits.
The historical `reserved_15` color is exposed as `mob`. A retained document
keeps its original spelling and a fresh document uses `mob`. Numeric account
colors use the legacy byte representation. Converting a retained structured
color to a number would discard extension fields, so that edit fails.
Missing history fields take the server defaults. Duplicate keys, out-of-range
values and excessive nesting fail validation.
As in the server's character reader, one `trash` key means skill slot 125.
The old JSON has no way to distinguish slot 126. A second key is rejected,
and the portable writer rejects a nonzero slot 126 instead of moving it.

A character or inventory save first renders the record's canonical text: compact JSON with sorted
keys and a final newline. It returns that text when the file held the same text or differed only
in the integers listed in `canonical_int_diff.h`, and after any other change to a file that was
canonical. Every other save edits the original document as described above, and adds new members
after the old ones. So does the save of a character with a skill past the named ones, or with an
RGB fallback color outside the palette, even when its file was canonical. Accounts, vaults,
exploits and claims always edit the document. `persistence_perf_benchmark` measures the time.

#### Verification

Run the independent `persistence_codec`, `legacy_player_codec` and `storage_fs`
suites plus the aggregate `PlayerPersistenceParity.*` tests. To compare a private
offline snapshot, set
`ROTS_PLAYER_SNAPSHOT` to its absolute lib directory and select
`PlayerPersistenceParity.AgreesWithTheServerOnEveryOfflineSnapshotFile`.
It compares each available category
through the old readers, including fresh serialization without source reuse.
The test prints counts and failure categories. Review any rejected records.
An optional private `ROTS_PLAYER_EXCEPTIONS` file contains one exact failure
category, a tab and a lib-relative path per line. Unexpected failures and stale
entries fail the run. Exceptions never authorize an import. Keep both the
manifest and snapshot out of version control.

### Phase 3C — offline world compilation

The gameplay loaders and online editors remain active. Use the new libraries
on an offline input tree and direct writes to a disposable copy.

* `world_codecs` reads the seven authored formats into owning documents.
  `parse` retains the entire source and byte ranges for each record.
  `serialize` scans the original fields, replaces changed values and checks
  the result against the requested document. Keep original bytes and
  record spans intact. Structural changes such as inserting a record need
  a separate editor policy. Tilde-terminated text accepts LF or decoded
  server line endings. The reader rejects comments outside zone commands,
  short reset rows that can consume the next line and room numbers that
  would fall outside the server's single read. It also rejects whitespace
  before a record marker where that format's loader would miss the marker,
  and a mobile, object or room section marker too long for the server's
  buffer.
* `storage_fs::WorldFiles` reads indexes relative to the absolute lib root
  of an `AtomicFileStore`. Construct it with the store and a diagnostic
  logger. Keep the log private because failures identify relative files
  and give zero-based byte offsets for malformed input. Pass the selected
  index explicitly for mini or new worlds. The reader stops at the first
  dollar-prefixed token. Save an edited document
  under its original format and index token in a transaction on that store.
  A stale source or invalid document aborts the batch. Commit before reading
  the new files. The same exclusive access and recovery rules apply as in 3A.
* `world_catalog::WorldCompiler::compile(files, diagnostics)` accepts a
  `WorldDefinitionStore` and a diagnostic logger. It reads the indexed
  scripts, zones and programs, then binds rooms, mobiles, objects and shops.
  It preserves source order for duplicate lookups, the distinct program
  search bounds, zone reset diagnostics and post-skin item stats. Missing
  shop keepers, trading rooms, stock rooms and product objects produce
  warnings. A failed load returns a storage error without a partial catalog.
* Keep the returned `WorldCatalog` alive for its borrowed views. Use
  `PrototypeCatalog` for read-only mobile, object and saved room lookups.
  Room indices exclude the extension head from dereferenceable storage.
  Spawn policy, player indexes, live counters and keeper activation belong
  to the host. A shop's omitted final closing hour remains absent.

See [world input verification](../../tests/fixtures/persistence/README.md)
for the public and offline comparisons.

### Phase 3D — accounts, characters and creation

The game keeps its loaders and writers. It now takes its rules from these
libraries. Two of them also offer services for saved records on a scratch tree.

* `class_catalog` holds creation points, the standard classes, the playable
  races, race traits and profession coefficients. Creation, levelling, the
  roster filter and `rotstool` all read them here. A race number or point value
  outside its table gets no modifiers or the nearest coefficient.
* `account_domain` holds the rules for names, email addresses, passwords and
  mailed codes. Live account functions call the same checks and field changes
  as `AccountService`, so a rule has one copy. The service reads and writes
  accounts through the storage interfaces. The host supplies random codes and
  mail through `SecretSource` and `EmailDelivery`, and may supply password
  hashing through `PasswordHasher`. `Sha512CryptHasher` (`$6$`) is for the
  offline tool only: with it, `rotstool` runs without `<crypt.h>` or `libcrypt`.
  The live server keeps the system's `crypt()`, so no password hashing of our own
  runs there.
  Its errors distinguish cases a player must not see. To a caller who has not
  signed in, answer every error as for an unknown address. Only `authenticate`
  signs a player in: confirming a code or finishing a reset succeeds for a
  blocked account too.
* `character_creation` rolls abilities for new characters and live rerolls, and
  builds the complete starting record of a level 1 character from a draft.
  Its rules for maximum hit points, mana and moves, practice sessions, skill
  knowledge, ability rises and experience per level serve new characters,
  `rotstool` and the live server alike. The server passes its own readings,
  such as stealth counting as 0 for body type 2, and keeps the messages,
  exploit records and saves.
  Draw order is part of its contract. The rule that makes the first player ever
  an implementor needs the player table and stays in the server.
* `roster_order` orders and filters an account's characters for the live roster
  and the repository. `old_enchantments` recognises old weapon enchantments
  for the server and the repository.
* `character_repository` commits a character with its account roster,
  belongings, history and vault in one batch. Within these libraries it alone
  writes rosters and `last_played_character`. Call `rebuild_index` before the
  first change. Share one transaction coordinator per backend and serialize
  all access. A change to a listed name, owner, ID or level invalidates other
  repositories' snapshots. A failed rebuild or partial commit invalidates all
  of them. Lookups retain the last local snapshot for inspection. Check
  `index_current()` before using it. Changes refuse a stale snapshot with
  `INDEX_STALE`, which a rebuild cures, and with `RECOVERY_REQUIRED` after a
  partial commit, when the stored files need inspection first. Other writers of
  accounts and characters commit through the same coordinator. `migrate_players`
  uses `commit_character_change`; `rotstool players import` publishes to an
  empty tree with no index and commits plainly. `AccountService` never changes a
  roster, so it uses `commit_unindexed_change`, which invalidates snapshots only
  when it stops halfway.

#### Damaged records

One bad character or account never blocks the others. `scan_accounts` and
`scan_characters` return what is usable, and a `ScanProblem` for each record that
is set aside or needs attention. `ScanProblem::Kind` lists the kinds. A record set
aside is left out of the index and never changed on disk. A scan fails only when
the storage does: `accounts/` or one of the game's letter folders in it is not a
real folder or cannot be listed.

`rebuild_index` succeeds whatever the scans report, and `problems()` then returns
their problems and its own. They hold addresses and names, so show them to staff
and never log them. A location can hold control characters from a file's name, so
clean it first. The repository logs only how many there are.

* **An account set aside** keeps its address and, when its record can be read, its
  account name. Registration refuses the address with `STORAGE_FAILED`. Nobody else
  can take its characters' names, as far as its record and its files show them.
* **A damaged character** harms only itself. It is never written over, and staff can
  repair its file or erase it.
* **A name that several usable accounts list** can be used by none of them: every
  change and login is `CONFLICT`. Edit the accounts until one is left, and rebuild.
* **An ID that several characters have** stops none of them. The host keeps them from
  playing at the same time.
* **An unfinished write** blocks saves of its file until staff clear it as described
  under "Recovery and durability". `load_for_login` looks for one each time and
  refuses the character with `RECOVERY_REQUIRED`. One beside only the backup or a
  vault does not stop a login. Until it is cleared the character cannot be renamed
  or deleted, whichever of its files it lies beside. One can also appear while the
  character is played. After `COMMITTED_CLEANUP_FAILED`, or a `CONFLICT` from a save,
  the host calls `check_writable`. On `RECOVERY_REQUIRED` it tells staff and the
  player, because later saves will fail too.

`load_for_login` asks the index as well as the files, so that nobody plays a
character that could not be saved: it needs one successful `rebuild_index`, and
refuses a character whose owner or ID the index does not agree with. After a repair
on disk, call `rebuild_index`. An index that is not current refuses no login by
itself, but it does refuse saves. The host rebuilds it and retries every save that
returned `INDEX_STALE`.

Some damage is not found this way:

* Scans do not read gear, so damaged gear shows only when its character logs in.
* An old account record that cannot be read gives no address. That address can be
  registered again, as on the live server, so the conversion must notice the record.
* A file is read whole, whatever its size, so a huge one can use up the memory of a
  32-bit server.

#### Differences from the live functions

* Renaming refuses a name that any account lists. The live command checks only
  the character's own account.
* Renaming stores the new name in the character record at once, where the server
  does so at the next save. The host still adds the name-change event.
* Renaming takes a migration backup along to the new name. The server leaves it
  behind under the old one.
* An unreadable account is reported as a storage failure. The live login and
  password reset hide it from the player, and a caller must do the same.
* The names of a damaged account's characters stay taken. The live server gives
  them away.
* A linked account folder and an old record outside a folder of its own are set
  aside, though the live server uses both. Give each such account a real folder
  before the switch.
* A folder without `account.json` keeps its address, unless it is empty or holds
  only `account.json.tmp`. The live server gives the address away.
* Two accounts with one account name both work. On the live server neither can
  sign in.
* Two accounts that list one character name lose that character until staff act.
  The live server refuses to boot, or refuses the name.
* The leftover of a crash during a save keeps its character from logging in. The
  live server writes over it.
* A save from before enchantments were recorded stays at its old schema while a
  weapon that looks enchanted has no prototype in the catalog, and a warning is
  logged. The live server marks such a save as current.
* A reset code is judged only when the account can be written. The live check
  answers even when a wrong code cannot be counted.

#### Verification

`Account*Rules.*`, `NewCharacter*`, `Creation*` and the integration groups
`character_creation` and `account_registration` record the server's behaviour.
The `*Parity*` and `*OnTheServer` suites compare each library with the server:
the same sequence of account operations, every playable race and standard class
seed for seed, race facts for every race number, and each repository change
against the server's own files. Run all of them before changing a rule. The
seeded records need the glibc random stream and skip themselves elsewhere.

The `account_registration` scenarios capture verification mail and exercise
the code prompt. Also run `make smoke-account` by hand for account or login
changes to exercise the proxy. CI skips that flow on a checkout without world
files.

Two live functions disagree about the perception of Beornings, Olog-hai and
Haradrim. The catalog holds the values new characters get, and
`utils::get_race_perception` keeps its three exceptions.

#### Before connecting gameplay

Besides the rejected saves and the power-loss guarantees described above, settle
these first:

* **The host must show `problems()` to staff** at boot and after each rebuild, and
  decide how many are too many to open the game with. The live server refuses to
  boot with more than 10 unreadable accounts.
* **Unfinished writes are cleared by hand.** Until something clears them at boot, a
  crash during a save keeps that player out.
* **Registration reads every account** to find a free name, each time.
* **Two kinds of field have no writer.** Neither service stores the roster sort
  or the account's shared preferences, which the live server writes with each
  save.
* **Two services write one account record.** Serialize every user of a store in
  one place, and stop both services after `RECOVERY_REQUIRED`.
* **Player IDs are never reused.** Use `PlayerIdCounter`, raised at boot as
  described above. A counter recomputed
  only from the player files at boot can hand out a deleted character's ID, and
  its archive then clashes.
* **A character file can be missing while its belongings remain.** The repository
  refuses to change or delete such a character, so repair it by hand.
* **Logins are recorded by the caller.** `authenticate` counts nothing. Report
  each outcome to `record_login_failure` or `clear_login_failures`.

`CharacterInitializer` repeats the pools, gold and flags that the server's own
start code sets. The seeded comparisons keep them equal until one of them goes.
