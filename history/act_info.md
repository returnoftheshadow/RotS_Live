# Historical comments from `src/act_info.cpp`

Verbatim pre-2026 developer comments archived from `src/act_info.cpp` to keep the source
readable without losing RotS design and engineering history. These notes are historical
snapshots and are not authoritative for current behavior.

## show-mount-to-char-rider-grammar

- **Source:** `src/act_info.cpp` (`show_mount_to_char`, lines `665-683` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * This function is ridiculously long, loopy, and hard to
 * understand; but it has finally reached a point where it will
 * display a mount with any number of riding characters without
 * implying anything untrue about any of the riders, all while
 * keeping itself decently within the bounds of english grammar.
 *
 * If you want to add a new positional message (a special message),
 * you need to not only add the are/is if block to the beginning of
 * your case, but you must also include it in the initial loop
 * through the rider list so that will_have_special_message is set
 * appropriately.
 *
 * On line1 and line2: nowhere in the code does line1 differ from
 * line2.  It is unclear what the purpose of splitting these two
 * arguments is.
 *
 * If 'color' is true, then we color this message.
 */
```

## show-mount-to-char-is-are-block

- **Source:** `src/act_info.cpp` (`show_mount_to_char`, lines `755-761` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
                /*
                 * If special_message is 0, then the last person in the list
                 * isn't doing anything, and thus we are seperated from them
                 * by either " and " or ", ", so we need to use 'are', not
                 * 'is'.  This is the is/are if block mentioned in the comment
                 * heading this function.
                 */
```

## show-mount-to-char-default-rider-clause

- **Source:** `src/act_info.cpp` (`show_mount_to_char`, lines `793-799` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
                /*
                 * If there's more than one rider, and at least one has a
                 * special message, we need to be sure that the message we
                 * generate does not imply that all of the other riders are
                 * affected by the same message, so they ALL get the special
                 * message "is here," if they didn't get one already.
                 */
```

## do-look-spirit-crash-history

- **Source:** `src/act_info.cpp` (`do_look`, lines `1364-1377` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
            /*
             * The next line was the cause of look spirit crashes.
             *
             * if(tmp_char && CAN_SEE(ch, tmp_char)) {
             *
             * Why does this line fail? Because tmp_char is produced by
             * generic_find if and only if the ch can see tmp_char.
             * That is, the can_see has to succeed otherwise tmp_char
             * will not be assigned.  The look spirit crash happened if
             * generic_find succeeds its can_see and generates tmp_char,
             * but then this line can_see fails and mud assumes there is
             * no tmp_char or tmp_objs; the result was referencing an
             * undefined pointer.
             */
```

## fame-war-column-layout

- **Source:** `src/act_info.cpp` (`MAX_LEADER_STRING`, lines `3633-3651` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * Controls the format of the output of fame war.  Each column
 * of the fame war output is as follows:
 *  |  #. | name race            | fame  |
 *   < 4 > <-------- 30 --------> <- 4 ->
 * Each number is a two place number, right justified with a period
 * and space following it.  Character names are limited by
 * MAX_NAME_LENGTH, which is currently 15 and the longest race string
 * is "the Uruk-Lhuth", which is 14 characters long.  Hence we give
 * 30 characters for the name and race.  3 are given for the fame
 * value, and one space is forced.  Hence the field is 4 wide.
 * The total is a 38 character field.  This leaves room for two spaces
 * between the two columns.
 *
 * Note that the standard terminal width is 80 characters, so with a
 * single space separating the two lists side-by-side, we cannot go
 * any higher than 39 characters per leader.
 */

```

## do-food-and-light-display-arrays

- **Source:** `src/act_info.cpp` (`do_food_display`, lines `4603-4611` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * The two functions "do_food_display" and "do_light_display"
 * are used to display the value_flags of food and light items.
 * They are not handled by the generic value_array, as messages
 * giving the filling and lenght values (respectively) of these
 * items are handled by two seperate arrays of Pros' ( Light
 * messages and Food messages).
 */

```

## do-identify-object-overview

- **Source:** `src/act_info.cpp` (`do_identify_object`, lines `4697-4720` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018`)

```text
/*
 * Identify object is what the spell Identify uses to glean objects stats
 * It uses a new selection of arrays to better describe an items information
 * in a more user-friendly manner.
 * Information given is as follows
 * - Object description.
 * - Objects action description.
 * - Item type, Material, Weight, and where its to be worn/wielded/used.
 * It then uses the test_array to display all relative "extra values"
 * the item has, based on its type.
 *
 * Several new arrays were used for this spell, most of which are
 * replicas to existing arrays, however the elements contain different
 * descriptive text. The arrays are as follows :
 *   - Wear_messages.
 *   - Material_messages.
 *   - Light_messages.
 *   - Food_messages.
 *   - Extra_messages. (used for extra item flags.)
 *   - Item_messages.
 *   - value_array. (used to display value_flag messages.
 *   - weapon_type.
 */

```

## do-identify-object-type-switch

- **Source:** `src/act_info.cpp` (`do_identify_object`, lines `4750-4756` at `80b7f569`)
- **Provenance:** `Noobinabox` (`2018-2023`)

```text
    /*
     * If an object type_flag is either Light or Food, its value_flags
     * are handled by two seperate fucntions, everything else
     * is handled via the value_array, which is the default
     * for the below switch.
     */

```
