# World files for persistence tests

The `world/` directory holds one synthetic file and one index for each of the
seven legacy formats. These files are inputs for loader and codec tests.

- `wld/11.wld` mixes LF and CRLF, has two trailing spaces on a description
  line and spells café with a single legacy byte (`0xe9`). Keep the raw bytes.
- `zon/11.zon` contains multiple owners, a numbered section heading, a long
  disabled command and a following keeper command. The zone loader test checks
  the order and the keeper's destination.
- `shp/11.shp` has two opening intervals and five trade types. The shop loader
  test checks keeper assignment, trading rules and opening times.

The other four files give each format a minimal example. The fixture directory
disables Git line-ending conversion. The manifest records byte lengths, SHA-256
digests and index membership for the seven files and their indexes.

Run these checks from the repository root.

```sh
python3 scripts/world_corpus_tests.py
python3 scripts/world_corpus.py --verify tests/fixtures/persistence/world-v1.json
```

For an intentional fixture change, generate a candidate with
`python3 scripts/world_corpus.py > build/world-candidate.json`. Compare it
with `world-v1.json` and commit the reviewed manifest with the fixture.

## Check a private offline snapshot

Use a local, immutable copy of the world tree. Keep its revision or snapshot ID
with the manifest in an ignored local build directory. Generate the manifest once,
before changing any loader or writer. Reuse that same manifest for subsequent runs.

```sh
python3 scripts/world_corpus.py --world "$WORLD_ROOT" > build/private-world.json
python3 scripts/world_corpus.py --world "$WORLD_ROOT" --verify build/private-world.json
```

The script reads each format's index and all sibling records with that extension,
including unindexed ones. It excludes backup subdirectories. Each private index
must list at least one file. Missing files, empty records, symlinks and malformed
index entries fail the check. Keep private manifests and world contents out of Git.

## Compare world definitions

Run the standalone `world_codecs`, `world_catalog` and `storage_fs` tests.
The public tests compare exact output before and after one edit per format.
The aggregate `WorldBootDeathTest.*` suite runs the server's own world
loaders in child processes. It also checks the committed edits through
both readers. A successful child must reach the final assertion because
some legacy loader failures exit with status zero.

For the optional tests set `ROTS_WORLD_SNAPSHOT` to the absolute directory
containing the verified, read-only `world` tree. Run the following filter
in the 32-bit test environment. Keep stdout and stderr, including verifier
diagnostics, in a restricted directory outside version control.

```sh
filter=WorldCodecs.RoundTripsEveryFileInTheOperatorSnapshot
filter=${filter}:WorldBootDeathTest.LoadsTheOperatorSnapshotLikeTheCompiledCatalog
timeout 1500 bin/tests --gtest_filter="$filter"
```

The codec check includes unindexed definitions. Only explicitly reviewed
unindexed non-definitions can be held separately as read-only byte copies
at `archive/<format>/<entry>` alongside `world`. Verify archive membership
against the reviewed snapshot before the run. Never create archive entries
automatically when parsing fails. Each archived input must still fail
definition parsing and match its original bytes. An indexed file cannot
use this path. The server and compiler read only indexed definitions.
`src/world_codecs/tests/roundtrip_departures.txt`, the list of accepted
byte differences, must stay empty.

The legacy comparison checks every table position as well as lookup
results. It compares the fields the server actually stores. The server
discards the mobile owner column and shop header number. For a missing
second closing hour there is no reliable legacy value to compare.
Recheck the same manifest after the run. Report only aggregate counts
and sanitized reasons.
