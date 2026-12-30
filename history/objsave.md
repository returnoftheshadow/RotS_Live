# Historical comments from `src/objsave.cpp`

Verbatim pre-2026 developer comments archived from `src/objsave.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## crash-obj2char-prototype-overlay

- **Source:** `src/objsave.cpp` (`Crash_obj2char`, lines `511-516` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
    /*
     * this function loads an object with a virtual number of
     * `object->item_number', and stores it in `obj'.  `obj'
     * is then the object "prototype."  we modify that prototype
     * with what is stored in the obj_file_elem `object'.
     */
```
