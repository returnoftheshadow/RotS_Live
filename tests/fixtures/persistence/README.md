# World files for persistence tests

The `world/` directory holds one synthetic file and one index for each of the
seven legacy formats. These files are inputs for loader and codec tests.
Editing a scenario or its integration world requires no change here.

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
python3 scripts/world_corpus.py --world "$WORLD_ROOT" > build/before-codecs.json
python3 scripts/world_corpus.py --world "$WORLD_ROOT" --verify build/before-codecs.json
```

The script reads each format's index and all sibling records with that extension,
including unindexed ones. It excludes backup subdirectories. Each private index
must list at least one file. Missing files, empty records, symlinks and malformed
index entries fail the check. Keep private manifests and world contents out of Git.

This baseline detects input drift. Phase 3 still needs real parse and write
round trips, byte comparisons after individual edits and field-by-field comparison
with legacy world loading for every virtual number.
