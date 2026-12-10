# Historical comments from `src/db.cpp`

Verbatim pre-2026 developer comments archived from `src/db.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## fread-line-smaug-provenance

- **Source:** `src/db.cpp` (`fread_line`, lines 3740-3747 at `80b7f569`)
- **Provenance:** `Noobinabox` (`2017-2025`)

```text
/*
 * Read to end of line into static buffer
 *  this function is an amended version found in Smaug - I think we should
 * credit them in some way, though to say that our code is in any way
 * smaug-based would be misleading.  On the other hand, this function is very
 * simple and we could have written it ourselves :)
 */
```
