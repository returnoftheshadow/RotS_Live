# Inputs for the first persistence extraction

The v1 manifest records the seven integration world indexes, all of their record
files and one synthetic shop outside the boot tree. The integration world deliberately
has an empty shop index. The sample exercises the shop file format without registering
a keeper in scenarios. Each row records a byte length, SHA-256 and index membership.
Raw bytes preserve mixed line endings, spaces, comments and non-UTF-8 input.

Run the following from the repository root on a checkout preserving the original
file bytes. CI uses Linux.

```sh
python3 scripts/world_corpus_tests.py
python3 scripts/world_corpus.py --verify tests/fixtures/persistence/world-v1.json
```

When changing the integration world intentionally, generate a candidate with
`python3 scripts/world_corpus.py > build/world-candidate.json` and review its diff
against the checked-in inventory. Update the inventory with the intended fixture
changes. Git retains the earlier inputs and hashes.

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
