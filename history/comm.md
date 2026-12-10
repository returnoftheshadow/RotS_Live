# Historical comments from `src/comm.cpp`

Verbatim pre-2026 developer comments archived from `src/comm.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## convert-string-pers-color-clobbering

- **Source:** `src/comm.cpp` (`convert_string`, lines `2568-2581` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2025`)

```text
/*
 * The PERS function (still capitalized because it used to be
 * a macro) returns a colored string that is terminated.  Thus,
 * the terminating color of the string terminates any other
 * color on the line, and we set the clobbered_color flag.  It
 * turns out that enemy is the only color that we do not wish
 * to use to color as a full line--that is why PERS takes care
 * of its own coloring.
 *
 * That is, we want to have:
 *   <HIT>You force your Will against <ENMY>*an Uruk*<NORM><HIT>'s X!<NORM>
 * But we don't want to have:
 *   <NORM>You wield <OBJ>a shadowy blade<NORM><NORM>.<NORM>
 */
```
