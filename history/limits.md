# Historical comments from `src/limits.cpp`

Verbatim pre-2026 developer comments archived from `src/limits.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## gain-exp-caps-and-negative-gain-note

- **Source:** `src/limits.cpp` (`gain_exp`, lines `404-417` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * Gain experience with sanity checking.
 *
 * Add experience to a character.  You can't gain more than 7000
 * experience from any single gain and you cannot lose more than
 * 10,000 experience from any single loss.  Furthermore, characters
 * can only gain experience if they're between levels 1 and
 * LEVEL_IMMORT - 1.
 *
 * NOTE: I can't think of any time when this function is used with
 * a negative gain.  Those cases always use gain_exp_regardless,
 * because I've never seen this 10,000 exp loss minimum come into
 * play.
 */
```
