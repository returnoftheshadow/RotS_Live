# Import an offline snapshot with rotstool

Use `rotstool operational import` to convert boards, postmaster mail, player kills
and site bans into a private directory for review. It reads the snapshot, checks
the complete conversion, stages the outputs together and reopens the published
files to verify them. The server continues using its existing files. This command
does not install the result or switch a running game.

**Keep both trees private.** Names, messages and site restrictions are recoverable
from JSON and even some filenames. Hex encoding is reversible. Board exports
preserve raw markup. Inspect them as untrusted text, never in a browser or on a
web server.

The import report names each refused, skipped or damaged input by its path
inside the snapshot, such as `file=boards/immort.bak`. It never prints an
absolute path, file contents, player or recipient names, or site text. A file
name chosen by whoever wrote the snapshot can still be private, so keep the
report as private as the trees.

## Prepare the tool and snapshot

On a supported Linux build host, run these commands from the repository root.
If you configured `ROTS_BIN_DIR`, substitute your binary directory for `bin`.

```sh
make configure
cmake --build build --target rotstool
bin/rotstool help
bin/rotstool help operational import
```

### Build and test natively on 64-bit macOS

`rotstool` has no 32-bit, `libcrypt`, or legacy server dependencies, so you can
build and run it natively on 64-bit macOS (Apple Silicon or Intel) without
Docker:

```sh
cmake -S src/tools/rotstool -B build-rotstool
cmake --build build-rotstool -j
ctest --test-dir build-rotstool --output-on-failure
build-rotstool/bin/rotstool help
```

To build offline, pass `-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=<path>` pointing
at an unpacked GoogleTest v1.17.0 tree. On hosts without glibc (such as macOS),
`rotstool_fixture_smoke` automatically runs with `--portable-random` because the
exact seeded attribute rolls depend on glibc's `rand()` stream;
`rotstool_readback_probe` (which links the legacy server libraries) stays in
the 32-bit Linux build. Password hashes produced by `fixtures write` use a
portable SHA-512-crypt (`$6$`) implementation compatible with glibc/libxcrypt.
Local macOS execution is the verification bar for native macOS builds.

Note that `ctest --test-dir build-rotstool` runs `rotstool_tests` (the
standalone command/boundary unit tests), symbol isolation, and the CLI smoke
tests. To run `Sha512CryptHasher`'s unit tests natively on macOS, build
`src/account_domain` standalone:

```sh
cmake -S src/account_domain -B build-account-domain
cmake --build build-account-domain -j
ctest --test-dir build-account-domain --output-on-failure
```

The five fixture unit-test files that verify parity against legacy server
headers (`rotstool_fixture_spec_tests.cpp`, `rotstool_fixture_maker_tests.cpp`,
`rotstool_fixture_lib_writer_tests.cpp`, `rotstool_fixtures_write_tests.cpp`,
and `rotstool_private_publication_tests.cpp`) remain in the 32-bit Linux
`ageland_tests` suite.

The separate `fixtures write` command creates test characters for the
[integration harness](../tests/integration/README.md). Keep it away from real snapshots.
In its messages and printed file paths, a backslash and any byte outside
printable ASCII appear as `\xHH`; spaces stay as they are.
It refuses a character such as `Con` or an email such as `con.smith@example.com`,
because `players import` cannot store their files on every system. New characters
get IDs above every ID in use:
see [Names and IDs in use](#names-and-ids-in-use).

1. Use a consistent, offline copy of the game's `lib` directory. Keep the original
   backup intact. Nobody may write to the snapshot or use the destination during
   the run.
2. Check the snapshot's build and backup records. Supply `--producer jammy-i386`
   only if they establish that the files came from the supported 32-bit,
   little-endian Ubuntu 22.04 server layout. The option is your attestation. A missing or unrecognized producer
   triggers exit 1.
   Neither the machine running the import nor file lengths prove the producer.
   Stop if the layout is unknown, mixed or different.
3. Prepare an existing, empty directory owned by the operator with mode `0700`.
   Use absolute paths with no `..` segments under trusted operator-controlled
   parents. Symlinked ancestors above the snapshot or destination root (such as
   `/tmp` or `/var` on macOS) are resolved automatically; symlinks at or below
   either root are refused. Because portable `std::filesystem` cannot eliminate
   path-based TOCTOU, keep parent directories under operator control for the
   duration of the run. Keep the trees separate. Neither may contain the other.
   Avoid case aliases and special files.
   A hidden file or a reservation from a previous run also makes a destination
   nonempty.
4. Reserve space for the outputs and temporary files. Keep the summary and error
   report in a third private location. Use fresh filenames for each run.

| Required input under the snapshot | What to check |
| --- | --- |
| `boards/` | A directory, possibly empty. Supply catalogued `*.boa` files with exact case, including `Alkar.boa` when present. A missing board is reported and skipped. A zero-byte board is truncated. Existing board projections are ignored. The separate `mail.boa` and its `mail.html` and `mail.index` projections are excluded. Any other regular file, such as a `.bak` copy, is skipped and reported, and its data is not converted. A name that differs from a catalogued or excluded name only in case, such as `general.BOA`, and any subdirectory fail validation. |
| `misc/plrmail` | A regular file containing whole 100-byte blocks. An empty file means no letters. A block whose tag is not a header, deleted, last or link marker is skipped with a warning when no letter links to it, as the server skips it at boot. A letter that links to such a block fails validation. |
| `misc/pklist` | A regular file containing whole 24-byte kill rows. Player IDs must not be negative. A 0 means the row does not name that player. A row with 0 for both players and for the victim's level is damaged and fails validation. An empty file means no kills. |
| `misc/badsites` | A regular file containing groups of four whitespace-separated tokens. Each group has a level (`new`, `select` or `all`), site, signed decimal timestamp and issuer. An empty file means no bans. |

The importer inventories the root, `boards` and `misc` before reading the four
stores. Even unrelated entries there must have portable names. Non-ASCII
names, names containing `~`, special files, symlinks, case collisions and
transaction reservations cause refusal. The importer leaves unrelated files
alone and never opens `misc/crimelist` or a skipped board file.
Do not create placeholders for missing required input or trim a damaged file
to make it pass.

The import reads up to 8 MiB per source file and 16 MiB total. Each output
may use up to 16 MiB, with 48 MiB total including projections. Each directory
scan allows 4,096 children. Limits are 32,768 records per source file and
65,536 overall, with at most 1,024 recipient groups. The `general` and
`immort` boards allow 500 posts each, the others 100.

The importer and the JSON stores accept historical post and letter bodies
up to 8,191 bytes, excluding any terminating NUL. Board headings can hold
512 bytes. Letters must have a nonempty body. The current game editor limits
new posts to 7,935 bytes and new letters to 4,000 bytes. Keep longer historical
text intact. If a storage limit is exceeded, stop and request a review of the
snapshot and required capacity.

## Run the import

This example uses a new private directory under an existing operator-owned
location. Replace the source and work parent with your own verified locations.

```sh
umask 077
snapshot=/private/backups/offline-lib
run=$(mktemp -d /private/imports/run.XXXXXXXX) || exit 1
mkdir -m 700 "$run/result" || exit 1
status=0
bin/rotstool operational import --source "$snapshot" \
    --destination "$run/result" --producer jammy-i386 \
    >"$run/summary" 2>"$run/report" || status=$?
printf 'rotstool exit %s\n' "$status"
cat "$run/summary" "$run/report"
```

Use the process exit code even if output capture fails. Every `rotstool` command
keeps its code when the reader of its output goes away. On exit 0 look for
`publication=complete cleanup=clean verification=passed`. Check skips and
counts against your snapshot inventory before releasing the private result
for review. If the report is missing or inconsistent, preserve the result and
investigate before using it.

| Output | Expected contents |
| --- | --- |
| `boards/<number>.json`, `boards/<name>.index`, `boards/<name>.html` | One set per present board. Display order, gaps and highest issued number survive. Empty boards keep their counter and get titled, empty projections. |
| `mail/name-<hex>.json` | One file per recipient after folding ASCII capitals to lowercase. Deleted blocks are excluded. |
| `pklist.json` | Full history including expired kills and references to missing players. |
| `badsites.json` | Site restrictions with original spelling and severity. |

Each mailbox, the kill history and the ban list run oldest first. Equal dates
keep source order, using ascending header offsets for mail. Counts refer to
posts, delivered letters, kill rows and restrictions. Missing boards and
excluded or skipped files add no entries. `skipped_files` counts the
uncatalogued files in `boards/`, each named on a
`SKIP ... reason=UNCATALOGUED_BOARD_FILE` line. Their data is not in the
result, so check each one before you rely on it. `wide_references` counts positive player IDs
above the old unindexed limit of 2147483645. `wide_rows` counts affected kill
rows once each. These IDs survive conversion.

`kills_without_player_killer` counts kill rows with killer 0. Either the
killer was an orc follower, a mob with no player ID, or an older server lost
the player's ID when it rewrote the history. The row does not say which.
`kills_without_victim` counts rows with victim 0, where an older server lost
the victim's ID. A row with both is in both counts. The missing ID cannot be
recovered. The importer keeps these rows because both point changes still
count, and leaves the `killer` or `victim` property out of `pklist.json`.

## Rehearse with synthetic data

Run the following examples in the same Linux shell with Python 3 available.
They use a new private temporary directory and explicitly construct the
supported input layout. No game data is needed.

```sh
umask 077
demo=$(mktemp -d /tmp/rots-import.XXXXXXXX) || exit 1
mkdir -m 700 "$demo/result" "$demo/refused" || exit 1
python3 - "$demo" <<'PY' || exit 1
from pathlib import Path
from struct import pack
import sys

root = Path(sys.argv[1])
for name in ("good", "bad"):
    boards = root / name / "boards"
    misc = root / name / "misc"
    boards.mkdir(parents=True)
    misc.mkdir()
    (boards / "general.boa").write_bytes(pack("<ii", 0, 8))
    (boards / "general.bak").write_bytes(pack("<ii", 0, 4))
    letter = pack("<ii16s16si56s", -1, -2, b"Ada", b"Bob", 42, b"Hi")
    (misc / "plrmail").write_bytes(letter)
    victim = 12
    restriction = "new"
    if name == "bad":
        victim = -1
        restriction = "no"
    kill = pack("<iiiBB2xii", 30, 11, victim, 20, 19, 7, -3)
    (misc / "pklist").write_bytes(kill)
    bans = f"all Late 30 Ada\n{restriction} Early 10 Eve\n"
    (misc / "badsites").write_text(bans, encoding="ascii")
PY
bin/rotstool operational import --source "$demo/good" \
    --destination "$demo/result" --producer jammy-i386
```

Expect exit 0, 23 absent boards, zero posts, one letter, one kill and two bans.
The report skips the leftover copy and the summary ends in `skipped_files=1`:

```text
SKIP boards file=boards/general.bak reason=UNCATALOGUED_BOARD_FILE
```

The six files are the three board outputs for number 1104 (`general`),
`mail/name-626f62.json`, `pklist.json` and `badsites.json`. The empty board
retains counter 8. The ban dated 10 precedes the one dated 30.

### Two bad records in one run

```sh
status=0
bin/rotstool operational import --source "$demo/bad" \
    --destination "$demo/refused" --producer jammy-i386 \
    >"$demo/bad-summary" 2>"$demo/bad-report" || status=$?
printf 'rotstool exit %s\n' "$status"
cat "$demo/bad-summary" "$demo/bad-report"
```

Expect exit 1, `errors=2` and an empty `refused` directory. Look for these
two diagnostic lines among the skipped boards and instructions.

```text
ERROR validate kills file=misc/pklist row=1 byte=8 field=victim reason=NEGATIVE_ID
ERROR validate bans file=misc/badsites group=2 byte=16 field=level reason=UNKNOWN_BAN_LEVEL
```

The victim starts eight bytes into the first row. The second ban level is
`no`. Resolve errors against the source records before making another
snapshot. A valid prefix alone cannot be imported.

### Occupied destination

Only after the successful rehearsal, try the following on the synthetic trees.

```sh
status=0
bin/rotstool operational import --source "$demo/good" \
    --destination "$demo/result" --producer jammy-i386 || status=$?
printf 'rotstool exit %s\n' "$status"
```

Expect exit 1 and the six original files unchanged. Use a fresh destination
for another rehearsal. Never empty an existing result to force a retry.

## Review unfinished posts

Examining a board while someone is writing can save a heading with no body
bytes. The importer keeps the post in place with its original number and an
empty body. It writes one warning to standard error for each such draft on
a successfully decoded board.

```text
WARN boards file=boards/general.boa vnum=1104 post=2 message=5 reason=DRAFT_AS_EMPTY
```

Here the second post on board 1104 has message number 5. Check it in the
original snapshot. The JSON and both board exports look exactly as they
would for a completed empty post. Only the draft produces a warning, so
keep the report with the snapshot if you need to tell them apart later.

## Review skipped mail blocks

At boot the server indexes header blocks and reuses deleted ones. It reaches
continuation blocks only through a letter's links, so a block with a tag the
format does not define is never shown or reused. Such a block can be a relic
of an older host, for example a deleted marker written big-endian. When no
letter links to it, the importer skips it too. When the rest of `plrmail`
decodes, it writes one warning with each such block's byte offset. It never
prints the block's contents or guesses its encoding.

```text
WARN mail file=misc/plrmail block=0 reason=UNKNOWN_BLOCK_IGNORED
```

A letter whose chain links to such a block is still refused.

The summary's `drafts` and `ignored_blocks` counts are independent of
`errors` and `omitted`. Warnings do not use up the 100 error details or change
the exit code.
They describe the input even if another file prevents publication. Always
check the final exit and verification status.

## Locate a failure

For invalid syntax, expect usage on standard error and exit 2. For an import attempt,
the summary goes to standard output. Skips, errors and recovery advice go to
standard error. Start with the phase, store and file, then use the coordinates
in the original, unchanged snapshot. Record numbers start at 1. Byte offsets
start at 0.

- `file` is the input path relative to the snapshot root. Every source,
  validation, skip and warning line about one input names it; a refused directory
  entry is named even when the importer never opens it. Space, backslash and
  any byte outside printable ASCII appear as `\xHH`, so a hostile name cannot
  forge a report line or send terminal control codes. A path cut short ends
  in `...`. Lines about the destination, staged outputs, verification and the
  summary name no input file.

  ```text
  ERROR source boards file=boards/General.boa reason=BOARD_NAME_CASE_MISMATCH
  ERROR source boards file=boards/archive reason=UNEXPECTED_BOARD_DIRECTORY
  ERROR source boards file=boards/odd\x1b[31m\x20\xc3\xa9 child=1 operation=list_name reason=INVALID_ARGUMENT
  ERROR source mail file=misc/plrmail operation=target system=2 reason=NOT_FOUND
  ERROR validate mail file=misc/plrmail block=100 field=file_size reason=TRUNCATED
  SKIP boards file=boards/Alkar.boa vnum=1135 reason=ABSENT
  SKIP boards file=boards/immort.bak reason=UNCATALOGUED_BOARD_FILE
  ```

- For boards, `vnum` identifies the object and `post` is the input position,
  independent of the message number. `artifact` identifies JSON, index or HTML.
- For mail, use the header byte and failing block offset in `plrmail`.
  A mailbox number identifies a group in export order.
- For kills, row *n* begins at byte `24 × (n − 1)`. For bans count groups of
  four tokens across line breaks.
- A `target` is a staged file in the batch. A `child` is a directory entry.
  Verification can report the sorted output position and original input position.
  `operation` and `system` identify a filesystem action and platform error number.

`unchecked` means a count is unavailable. A reported zero means an inspected
collection contained no entries. `scan=incomplete` means some data could not
be inspected safely. Even a complete scan may omit details. The normal detail
limit is 100, plus the first later commit, rollback, cleanup and verification
failure. `errors` includes observed issues beyond that limit and
`omitted` counts suppressed details. Neither counts unknown problems in
unscanned data. Use the per-store counts such as `bans_errors` to find affected
stores. For limit failures, look for the threshold and unit, such as
`limit_bytes=50` for a site. Check rollback, cleanup and verification messages
separately.

## Decide what to do next

| Exit | State | Operator action |
| --- | --- | --- |
| 0 | Published, verified and clean | Review privately. |
| 1 | No publication or clean rollback | Correct the cause first. Use an empty destination for a new run. |
| 2 | Invalid command usage | Check `bin/rotstool help operational import` and supply each option once. |
| 3 | Unpublished with cleanup pending | Preserve and inspect remaining scratch files before proceeding. |
| 4 | Publication uncertain or partial | Preserve the entire destination for recovery. Do not retry. |
| 5 | Published and verified with cleanup pending | Inspect remaining scratch files. Do not replay the import. |
| 6 | Published but verification failed | Quarantine the result for comparison. Do not use or retry. |
| 7 | Published with verification and cleanup failures | Quarantine all files and investigate both failures. Do not use or retry. |

**Simulated partial publication.** If a board JSON file was published, its
index failed and rollback also failed, expect exit 4. Keep the snapshot,
reports and entire destination together under restricted access, including
hidden `.rots-txn-` directories. Have the operator responsible for recovery
inspect them exclusively. Do not rename, delete or copy individual files
into another result.

**Interrupted process.** A caught exception during commit can return 4.
A crash or interruption may leave no trustworthy exit or final report.
Assume partial publication in that case. Quarantine the entire tree and
follow the same recovery procedure. Never configure automatic retries.

## Import an offline copy of the player data

`rotstool players import` converts accounts, characters, inventories, exploit
histories and vaults from a frozen copy of the game's `lib` directory. It
never changes the copy, and the server does not read the result by itself.

**Keep the copy, the result and the report private.** They hold emails and
character names, and the copy's player files hold passwords anyone can
recover. Do not run a game on the result while it holds an `unclaimed/`
folder: today's server does not see those characters, so a new player could
take one of their names.

1. Copy the live folders into a **new, empty** directory. The game renames a
   player file on every save, so updating an older copy in place leaves
   duplicates, which are held.
2. Prepare the destination, producer confirmation and output files as for the
   operational import above. The same path rules apply.

| Read from the snapshot | Notes |
| --- | --- |
| `players/` | Required, with its letter folders `A-E`, `F-J`, `K-O`, `P-T` and `U-Z`. Current characters. |
| `accounts/` | Required, with the same letter folders and `ZZZ`, which holds accounts whose email does not start with a letter. A damaged account, a damaged vault or an account folder without its `account.json`, even an empty one, refuses the whole import, because its characters could look unowned. |
| `plrobjs/`, `exploits/` | Required, with the same letter folders as `players/`. Without them characters would lose their belongings or history. |
| `players/ZZZ/`, `plrobjs/ZZZ/`, `exploits/ZZZ/`, `legacy_archive/` | Counted, never opened, and may be missing. |
| `misc/highest_player_id` | Not read or written by the import. Keep it in the copy, because you must [carry it over](#carry-over-the-highest-player-id) afterwards. |

#### Missing folders

The run names every missing folder at once and publishes nothing:

```text
ERROR source players file=accounts/P-T reason=REQUIRED_SOURCE_DIRECTORY_MISSING
```

Look at the original first. A folder that exists there was lost while copying, so copy
again. If the original has no such folder either, confirm it with `--without <folder>`,
one flag per folder, such as `--without accounts/P-T` or `--without plrobjs`.
Confirming a whole folder covers its letter folders. Confirming a folder that exists is
refused.

- **`accounts/`:** the game makes a letter folder when it first saves an account there, so
  an original can lack one.
- **`plrobjs/` and `exploits/`:** `make setup` makes these letter folders and the game never
  does, so a missing one usually means an incomplete copy.
- **`players/`:** there is no flag for it or its letter folders, because a copy that lacks
  characters is of no use. The game never makes them either. If the original really lacks
  one, make that folder, empty, in the copy.

**Use `--without accounts`, or one of its letter folders, only for a rehearsal** unless the
original lacks the folder too. Characters that belong to an account can otherwise be
exported as unowned, and anyone who knows such a character's old password could later
claim it.

#### An account folder without its record

```text
ERROR validate players file=accounts/P-T/tester@example.com/ reason=MISSING_ACCOUNT
```

A name that ends in `/` is a folder that holds nothing. The copy may have lost its files,
for example because the copying user could not read them. Compare it with the original:

- If the original folder holds an `account.json`, copy again as a user who can read it.
- If the original folder is empty too, or holds only `account.json.tmp`, the game was stopped
  while it created the account, and ignores the folder. Remove it from the copy only.
- If the original folder has no `account.json` but holds a character's files, an account lost
  its record. Do not remove the folder. Find an older backup of the record first.

Hidden folders, such as `accounts/P-T/.trash`, are skipped, as the game skips them.

**Nothing in the copy shows that a whole account folder is missing.** Its characters are then
left out, or exported as unowned. Count the account folders in the original and in the copy,
and copy again if the numbers differ:

```sh
find <dir>/accounts -mindepth 2 -maxdepth 2 -type d ! -name '.*' | wc -l
```

Run the tool as the user who owns the destination, never as root.

```sh
umask 077
snapshot=/private/backups/offline-lib
run=$(mktemp -d /private/imports/run.XXXXXXXX) || exit 1
mkdir -m 700 "$run/result" || exit 1
bin/rotstool players import --source "$snapshot" \
    --destination "$run/result" --producer jammy-i386 \
    >"$run/summary" 2>"$run/report"
printf 'rotstool exit %s\n' "$?"
cat "$run/summary"
```

About 4,500 characters take half a minute with an optimized build and several
minutes with a debug build, mostly hashing passwords.

### Review held characters

A character with a damaged file is held out whole. If any is held, the first
run publishes nothing, exits 1 and names each file:

```text
HELD players file=plrobjs/A-E/bilbo.obj character=bilbo reason=INVALID_INVENTORY
```

Inspect them, then repeat the run with `--accept-held` and the exact number
from `held=` in the summary. Any other number is refused. **The number belongs to
this copy only.** Only the count is compared, so in a newer copy another character
could take the place of one you reviewed. Review the list again for each copy. Held
characters exist only in the snapshot, so keep it. An account's published list still
names its held characters.

| Reason | Meaning |
| --- | --- |
| `INVALID_PLAYER`, `INVALID_INVENTORY`, `INVALID_EXPLOITS` | The file has something the converter does not recognise or cannot keep. The game may still load it. Have a person read the file, then either correct it in a new copy of the snapshot and run again, or accept the hold. |
| `MISSING_INVENTORY`, `MISSING_EXPLOITS` | The account has the character's own file, named on the line, but its `.objects.json` or `.exploits.json` is gone, and there is no older one in `plrobjs/` or `exploits/`. See [Lost belongings or history](#lost-belongings-or-history). |
| `AMBIGUOUS_VERSION` | Several versioned player files share the name, or a file in `players/` that was refused as `UNEXPECTED_FILE` has it. That file could be the character's latest save. |
| `NAME_CONFLICT` | The file names another character. |
| `ID_CONFLICT` | The player ID differs from the file name's, or another character has it. When the line names an older file in `players/`, that file has another ID, so it belongs to another player of the same name unless an immortal changed the ID. |
| `MISSING_PLAYER` | An account lists a character with no player file. |
| `POSSIBLY_OWNED` | No account lists the character, but a file in an account's folder has its name. Find its owner before anyone can claim it. |
| `STRAY_FILE` | An account lists the character, and an unused file in an account's folder has its name. Its belongings may be in the wrong place. |
| `UNPORTABLE_NAME` | The name is reserved on some systems, such as `con`, or two of an account's characters keep their belongings in folders whose names differ only in case. See [Folders that differ only in case](#folders-that-differ-only-in-case). |
| `UNEXPECTED_FILE` | The game would not have written this file there. In `players/`, a character it names is held as well, unless its account has its own copy. In an account's folder, it may be a character that lost its place on the list. |

#### Lost belongings or history

The game writes a character's three account files together and never removes one alone, so
`MISSING_INVENTORY` and `MISSING_EXPLOITS` nearly always mean that the copy lost a file. If
the original has it, copy again. `--without plrobjs` and `--without exploits` do not change
this: they confirm that the folders for older files are absent, not a file in an account's
folder. When both files are gone, only the first is named.

In one rare case the original lacks a file too. An immortal linked the character with
`account addchar`, then changed it with `set file` before its player first chose it, so the
game never converted it. The original then holds nothing to copy. Accepting the hold would
leave the whole character out, so in a new copy write the file the game gives a new character,
beside the one the line names, and run again:

- `<name>.exploits.json`: `{"records":[],"version":1}`
- `<name>.objects.json`:

  ```json
  {"aliases":[],"board_points":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"followers":[],"objects":[],"rent":{"gold":0,"net_cost_per_hour":0,"nitems":0,"rentcode":1,"spare0":0,"spare1":0,"spare2":0,"spare3":0,"spare4":0,"spare5":0,"spare6":0,"spare7":0,"time":0},"version":2}
  ```

Do this only when you know that the original has no such file.

A line that starts with `RESCUED` is a published character whose own items were
complete but whose later data was cut off. `lost=` names what is missing:

```text
RESCUED players file=plrobjs/F-J/frodo.obj lost=followers
```

#### Folders that differ only in case

An account's record can name a folder for a character's belongings, such as
`Old/frodo.objects.json`. When another of its characters uses `old/`, some systems cannot keep
the two folders apart, so both characters are held as `UNPORTABLE_NAME`. To import them, move the
files into one folder in a new copy, change each `object_path` in the account's `account.json` to
match, and run again.

### Check the result

| Output | Contents |
| --- | --- |
| `accounts/<letters>/<email>/` | The account, its vaults and its characters, where the game keeps them. |
| `unclaimed/<letters>/<name>.*.json` | A character no account owns, with its inventory and exploit history. |
| `unclaimed/<letters>/<name>.claim.json` | Its player ID and a salted hash of its old password. Only the first 10 characters typed count, as before. |

`<letters>` is the game's own grouping: `A-E`, `F-J`, `K-O`, `P-T`, `U-Z`, or
`ZZZ` for a name that does not start with a letter. A claim marked `staff_only`
had a blank, damaged or placeholder password, so an immortal must link that
character.

In the summary, `owned` and `unclaimed` count published characters, and
`staff_only` the unclaimed ones without a password. `without_inventory` and
`without_history` count published characters that had no object or exploit file.
`leftovers` are older files of a character published from newer ones, and old
`.migration.json` backups, which are never published because they can hold a
password. `orphans` are object or exploit files of
no current character, and `unrelated` are hidden files, files in hidden folders
under `accounts/`, and files outside the letter folders.
`owned`, `unclaimed` and the held characters must add up to the characters in
your snapshot.

A power failure right after the run can lose files the tool reported as written. Run
`sync`, and keep the snapshot until the result is backed up.

#### Carry over the highest player ID

**Do this before any program creates a character on the result.** The game keeps the
highest player ID ever used in `misc/highest_player_id`. The import does not write that
file, and leaves out deleted and held characters. Without it, their IDs can be given to new
characters.

The file must hold one number from 1 to 2147483646. Look at it, then copy it as the user who
ran the import. The game must run as that user too. If another user will run it, change the
owner of the whole result, this file included, before the game starts.

```sh
cat "${snapshot:?}/misc/highest_player_id"
mkdir -p -m 700 "${run:?}/result/misc" &&
    cp "${snapshot:?}/misc/highest_player_id" "${run:?}/result/misc/highest_player_id"
```

**Do not repeat this step once a program has used the result.** The number there can be higher
by then, and copying the old one over it lowers it.

- If the live game has run since the copy was made, its record can be higher. Use the higher
  number, and never a lower one.
- If the copy has no such file, or a damaged one, look for it in the original and its newest
  backup. If there is none, write a number well above any player ID you know of. No command
  finds the highest one yet. The third number in a name in `players/`, such as 42 in
  `bob.5.1.42.17.0`, is a player ID: take the highest you see there and add a wide margin,
  such as 100000. Deleted characters' files in `players/ZZZ/` do not show theirs. The result
  must not be above 2147483646.

#### Exit codes

Exit codes and recovery are the same as for the
[operational import](#decide-what-to-do-next).

`errors` counts every failure. The report prints the first 20, then the first
later commit, rollback, cleanup and verification failure, so many cleanup
failures cannot hide a failed verification. `omitted` counts the rest.

## Restore an archived character

When an account takes over an old character, the game moves the character's old files to
`legacy_archive/`. `rotstool legacy restore` copies them back. Stop the game first, and
keep a copy of the `lib` directory.

```sh
bin/rotstool legacy list --lib /private/offline-lib pippin
bin/rotstool legacy restore --lib /private/offline-lib --unlink pippin
```

`--unlink` is needed when an account lists the character. It backs up the account's copy,
and any `plrobjs/` and `exploits/` files later saves left, to
`legacy_archive/<letters>/<name>/replaced-account-<time>-<id>/`, then takes the character
off the account. With several archived bundles, choose one with `--bundle <id>`.

The account's copy includes `<name>.migration.json`, a backup that an early conversion could
leave. It can hold the character's old password, so keep the `replaced-account-` folder as
private as the player files.

On success it prints one line, separated by tabs: the character, the bundle, `unlinked` or
`none`, the number of files copied and, after `--unlink`, `backup=` with the backup's name.
`none` means that no account listed the character.

The restore stops, changing nothing, while the character has a live player file, or a live
`plrobjs/` or `exploits/` file that `--unlink` does not set aside. This holds even when the
bundle has no such file, because the old character would come back with the gear or history
of a later save. Check whom the file belongs to, move it out of the folder and run again.

### Recover an interrupted restore

A run that was stopped can leave files under a temporary name. The next run then refuses,
names them and names the newest account backup, if there is one:

- `.<file>.restore-pending` in a letter folder of `players/`, `plrobjs/` or `exploits/`: an
  unfinished copy of a file from the bundle. Every restore, with or without `--unlink`,
  copies under this hidden name first, so a live file is never cut short;
- `plrobjs/<letters>/<name>.obj.replaced-pending` and
  `exploits/<letters>/<name>.exploits.replaced-pending`: files that `--unlink` replaces;
- `<name>.character.json.delete-pending`, and the same for `objects`, `exploits` and
  `migration`, in the account's folder. The message leaves out the folder, because it is an
  email address. Find it with `find <dir>/accounts -name '<name>.*.delete-pending'`. The game
  uses the first three names too while it deletes a character.

Keep the game stopped until you have finished, and copy the `lib` directory before you start. A
starting server settles `.delete-pending` files itself: it puts them back when the account still
lists the character, and deletes them when it does not. Delete each
`.restore-pending` file, because the bundle still holds the whole one. Then look at the
`characters` in the account's `account.json`, and pick the case that fits.

**The account still lists the character, or the run had no `--unlink`.** The restore did not
finish. Undo it, then run it again. Without `--unlink`, only step 2 applies.

1. Rename each `.delete-pending` file back by removing that ending.
2. Delete the character's live files in `players/<letters>/`, `plrobjs/<letters>/` and
   `exploits/<letters>/` that are the same as those in the bundle. The restore put them there,
   and the bundle keeps them. Leave a live `.obj` or `.exploits` file that differs and has no
   `.replaced-pending` file beside it: it was never replaced. If any other file differs, stop
   and find out where it came from.
3. Rename each `.replaced-pending` file back by removing that ending.

**No account lists it, and there is a restored live player file and a backup.** The character
is off the account, so do not run the restore again.

1. Check that the restored files are the same as those in the bundle.
2. Check that each pending file is the same as the one in the newest backup, then delete the
   pending file. If one has no match in the backup, move it out of `lib` and keep it.

**No account lists it, and there is no live player file.** The restore never ran: the game
was stopped while it deleted the character. Move the `.delete-pending` files out of `lib`,
keep them, and run the restore. A backup the message names is from an earlier restore.

A run stopped before it set anything aside leaves at most an extra backup. One stopped
between two copies can leave no file under a temporary name. The next run then says that a
live file already exists: do step 2 of the undo, then run it again.

## Export an offline object catalogue

Use `rotstool catalog objects` to render an HTML object catalogue from a
read-only offline `lib` directory without starting the game server:

```sh
make configure
cmake --build build --target rotstool
bin/rotstool help catalog objects
bin/rotstool catalog objects --lib /private/offline-lib \
    --output /private/out/objects.html all
bin/rotstool catalog objects --lib /private/offline-lib \
    --output /private/out/weapons.html slash 2h
```

Accepted selector words match `obj2html`: `all`, top-level types (`light`,
`scroll`, `wand`, `staff`, `weapon`, `fireweapon`, `missile`, `treasure`,
`armor`, `potion`, `worn`, `other`, `trash`, `trap`, `container`, `note`,
`drinkcon`, `key`, `food`, `money`, `pen`, `boat`, `fountain`, `shield`,
`lever`, `keyring`), weapon kinds (`whip`, `flail`, `slash`, `pierce`, `crush`,
`pound`, `smite`, `cleave`, `stab`), handedness (`1h`, `one-handed`, `2h`,
`two-handed`), and armor wear slots (`head`, `neck`, `about`, `body`, `waist`,
`arms`, `wrist`, `hands`, `finger`, `legs`, `feet`).

**Treat exported HTML as untrusted data.** Object short descriptions are
emitted as raw markup to match the in-game `obj2html` command. Do not publish
the output directly on a web server or open it with scripting enabled.

1. Pass absolute paths with no `..` segments for both `--lib` and `--output`
   (relative paths and paths containing `..` fail with exit `1`). Symlinked
   ancestor directories above `--lib` or above `--output`'s parent folder
   (such as `/tmp` on macOS) are resolved and accepted; a symlink at `--lib`
   itself or at `--output`'s parent folder is refused.
2. The parent directory of `--output` must already exist, be private to the
   operator (mode `0700` on POSIX), sit under trusted ancestor directories,
   and sit outside `--lib`. (The CLI checks mode bits on the output parent
   directly, not ownership or non-sticky permissions on higher ancestors. On
   Windows it always refuses with `PRIVATE_DIRECTORY_REQUIRED` because portable
   filesystem mode bits cannot establish ACL privacy.)
3. The target filename must not already exist. The command stages the rendered
   HTML inside a private `.rots-catalog-*` subdirectory next to `--output`,
   verifies the closed file against the rendered bytes, and publishes with a
   hard link (never overwriting an existing file or symlink).
4. World loading and compilation use the null diagnostic logger, so error
   output never echoes world text or source paths. A symlink inside `--lib`
   at a world file, or at a folder on the way to one, is refused with
   `reason=WORLD_LOAD_FAILED`; put the real files in the offline copy.

### Rehearse against the synthetic world

```sh
umask 077
demo=$(mktemp -d /tmp/rots-catalog.XXXXXXXX) || exit 1
mkdir -m 700 "$demo/lib" "$demo/out" || exit 1
cp -R tests/fixtures/persistence/world "$demo/lib/world" || exit 1
bin/rotstool catalog objects --lib "$demo/lib" \
    --output "$demo/out/objects.html" all
```

Expect exit 0 and `tables=1 entries=1 problems=0 matches=0` on standard output.
Re-running with the same `--output` path or with an invalid selector such as
`bogus` refuses without overwriting the file:

- `bogus` exits 2 with usage on standard error.
- Re-running onto the occupied `$demo/out/objects.html` exits 1 with
  `reason=OUTPUT_ALREADY_EXISTS` and leaves the original file untouched.

### Exit codes and recovery

| Exit | State | Operator action |
| --- | --- | --- |
| 0 | Published and verified (check stderr for cleanup warnings) | Review privately. If stderr reports `STAGING_CLEANUP_FAILED`, keep the verified output and remove the named `.rots-catalog-*` directory manually without retrying. |
| 1 | Preflight, load, render, publish or verification failed | Inspect the fixed `stage`/`item`/`reason` fields on stderr. If `recovery=` names `output_changed_leave_for_manual_recovery` or a `.rots-catalog-*` directory, clean up manually before retrying with a fresh output path. |
| 2 | Invalid command usage or selector | Check `bin/rotstool help catalog objects` and supply `--lib`, `--output` and `all` or valid keywords once each. |

## Names and IDs in use

`fixtures write` must not give a new character a name or ID that is taken, and
`legacy restore` must not bring back a character whose ID another one uses. Both
look in the same places:

- the characters each account in `accounts/` lists, including one stored in a
  subfolder of the account's folder. The file the game would use counts too;
- every file in the lettered folders of `players/` and in `players/ZZZ`, which
  also keeps JSON copies of deleted characters. Both the ID in a file's name and
  the one inside it count. Files whose names start with `.` or `CVS` are skipped,
  as the game skips them;
- the characters in `unclaimed/`.

Both commands stop, changing nothing, when an ID could be missed:

| Problem | Notes |
| --- | --- |
| A symbolic link | Anywhere the scan looks. |
| An account record that is damaged, or in the folder of another email | An old record outside any account folder is accepted. |
| A character file that is damaged | For a legacy file, an `idnum` line without a readable number. |
| A legacy file with contents but no ID, in its name or inside | An empty file is accepted, and so is an ID of 0. A name such as `bob.bak` gives no ID, so such a file needs one inside. |
| A file over 1 MiB, or one that cannot be read | |

The restored character's archived copy may hold no ID, in its name or inside. Then there
is nothing to compare, and `legacy restore` checks only the account records.

An account may list a character whose file is missing. The commands then print a
warning, and the name stays reserved.

The commands still differ in a few cases:

- When it looks for IDs, `legacy restore` ignores other files of the character it is
  restoring, except a link in `players/`.
- For a name with letters or gaps where its five numbers belong, such as
  `bob.x.y.42.z.w` or `bob..2.42.4.5`, and for a folder in `players/`,
  `fixtures write` counts the name and any ID it can read. `legacy restore`
  ignores all of these for other characters, though the game does not. For the character
  it is restoring, a name with gaps counts as a save, as in the game.
- When an account gives a path that cannot be the character's, `legacy restore`
  stops. `fixtures write` reads the file the game would use.
- When an account record lists characters but has no email, `fixtures write`
  stops. `legacy restore` carries on.

If a legacy file has two `idnum` lines, both commands use the first. The game uses
the last.
