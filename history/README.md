# Historical Source Comments

Verbatim pre-2026 developer comments archived out of `src/` to keep the source code concise and
scannable without losing RotS design rationale, balance notes, war stories, and legacy
engineering documentation.

> **Note:** Every excerpt here is a verbatim historical snapshot from before the 2026 comment
> clarity pass (commit `80b7f569`). These notes preserve historical intent and context and are
> **not** authoritative specifications for current server behavior (see `docs/` for current specs).

The archive retains six excerpts whose source was removed in #643 and #644.
These cover `combat_manager`, `wait_functions`, `fread_line`, and the two object-level
and weight helpers in `object_utils.cpp`. Use the source revision in each entry to
read the original code.

Surviving sites in `src/` carry a single-line pointer such as:

```cpp
// History: history/fight.md#damage-shield-spell-designs
```

## Archive index

| Archive | Source file(s) | Entries |
|---|---|---:|
| [act_info.md](act_info.md) | `src/act_info.cpp` | 8 |
| [act_move.md](act_move.md) | `src/act_move.cpp` | 1 |
| [act_obj1.md](act_obj1.md) | `src/act_obj1.cpp` | 1 |
| [act_othe.md](act_othe.md) | `src/act_othe.cpp` | 2 |
| [ban.md](ban.md) | `src/ban.cpp` | 1 |
| [boards.md](boards.md) | `src/boards.cpp` | 1 |
| [combat_manager.md](combat_manager.md) | `src/combat_manager.cpp` | 2 |
| [comm.md](comm.md) | `src/comm.cpp` | 1 |
| [config.md](config.md) | `src/config.cpp` | 1 |
| [consts.md](consts.md) | `src/consts.cpp` | 1 |
| [db.md](db.md) | `src/db.cpp` | 1 |
| [fight.md](fight.md) | `src/fight.cpp` | 9 |
| [graph.md](graph.md) | `src/graph.cpp` | 2 |
| [handler.md](handler.md) | `src/handler.cpp` | 2 |
| [limits.md](limits.md) | `src/limits.cpp` | 1 |
| [mage.md](mage.md) | `src/mage.cpp` | 15 |
| [mail.md](mail.md) | `src/mail.h` and `src/mail.cpp` | 7 |
| [mystic.md](mystic.md) | `src/mystic.cpp` | 3 |
| [obj2html.md](obj2html.md) | `src/obj2html.cpp` | 4 |
| [object_utils.md](object_utils.md) | `src/object_utils.cpp` | 2 |
| [objsave.md](objsave.md) | `src/objsave.cpp` | 1 |
| [pkill.md](pkill.md) | `src/pkill.h` and `src/pkill.cpp` | 6 |
| [ranger.md](ranger.md) | `src/ranger.cpp` | 19 |
| [script.md](script.md) | `src/script.cpp` | 1 |
| [shapescript.md](shapescript.md) | `src/shapescript.cpp` | 1 |
| [spec_pro.md](spec_pro.md) | `src/spec_pro.cpp` | 6 |
| [spell_pa.md](spell_pa.md) | `src/spell_pa.cpp` | 5 |
| [spells.md](spells.md) | `src/spells.h` | 2 |
| [utility.md](utility.md) | `src/utility.cpp` | 2 |
| [wait_functions.md](wait_functions.md) | `src/wait_functions.cpp` | 1 |
| [zone.md](zone.md) | `src/zone.cpp` | 7 |
