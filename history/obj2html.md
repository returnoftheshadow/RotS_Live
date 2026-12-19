# Historical comments from `src/obj2html.cpp`

Verbatim pre-2026 developer comments archived from `src/obj2html.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## type-structure-and-handed-subtypes

- **Source:** `src/obj2html.cpp` (`handed_keywords`, lines `76-115` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
/*
 * The type structure.
 *   - The 'title' field is displayed as the title of the table
 *     corresponding to this type;
 *   - 'keywords' is a NULL-terminated list of strings that
 *     associate input from the user with this type.
 *   - The 'typemask' stores which values from get_typemask()
 *     correspond to this type.
 *   - get_typemask() returns a bitvector of type-dependent data
 *     when given an object.
 *   - 'subtypes' is the list of subtypes of this type.
 *   - 'to_output' is for RUNTIME use!  During the declarations
 *     here, it should always be NULL.  It is used to hold all
 *     items which have been approved and are to be output as an
 *     item of this type.
 *   - 'num_to_output' is for RUNTIME use!  During these declarations,
 *     this value should be zero.  'num_to_output' is the number of
 *     objects stored in the to_output list.
 *   - 'valid_types' is for RUNTIME use!  During these declarations,
 *     it should always be set to zero.  It contains a bitvector that
 *     is set depending on what arguments the user supplies.  If the
 *     user requested to see a certain type, it will be set in valid_
 *     types.
 */
/*
 * XXX: rewrite: get_typemask should be compare, anything that uses
 * get_typemask should instead check to see if compare returns 0 to
 * determine whether two items are of the same type mask.  No, this
 * is a different thing completely.  Compare function should be diff-
 * erent.
 */

/*
 * Weapon subtypes: currently, for every weapon type we only consider
 * an object a subtype depending on how many hands are required to
 * wield it.  This depends on bulk; the formula used in do_wield to
 * cause an automatic two-hand wield is: wield two-handed if bulk is
 * greater than 4.  In order to allow our user to specify multiple
 * bulks, we have to shift this into a bitvector.
 */
```

## build-output-sorting-plan

- **Source:** `src/obj2html.cpp` (`build_output`, lines `819-824` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
                /* Now insert the item into the table in a type-dependent order */
                /* XXX: Right now, we're just sorting by level.  Once we make
                 * item-dependent comparison functions, we'll be able to sort
                 * in item-dependent fashion.
                 */
                /* Find where to insert to preserve sorted order */
```

## dump-output-character-argument

- **Source:** `src/obj2html.cpp` (`dump_output`, lines `839-843` at `80b7f569`)
- **Provenance:** `noobinabox` (`2019`)

```text
/*
 * XXX: The only reason we have a character argument here is to allow
 * per-vnum output.  This can probably be removed once the the whole
 * system is known to be working.
 */
```

## dump-output-empty-table-guard

- **Source:** `src/obj2html.cpp` (`dump_output`, lines `852-856` at `80b7f569`)
- **Provenance:** `Noobinabox, noobinabox` (`2019-2023`)

```text
            /*
             * XXX: The num_to_output check is only here to protect the
             * GET_ITEM_TYPE call from operating on a null to_output list.
             * Once we have per-type headers, we won't need this at all.
             */
```
