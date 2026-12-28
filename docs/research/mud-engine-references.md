# MUD Engine References for the C++17 Modernization

External MUD/MU* codebases and engines compiled as architectural references while migrating RotS (a CircleMUD/DikuMUD derivative) toward modular, cross-platform standard C++17 (see `src/components/README.md` and `src/components/CATALOG.md`).

> **Scope note:** Most active C++17/C++20 MUD codebases are modernized live games or scripting-VM drivers rather than drop-in engines that can host a Diku-derivative's bespoke world data and rules. The proven pattern for long-running Diku descendants is incremental in-place modernization—isolating tested, portable C++ components behind narrow boundaries while keeping the live server running.

---

## 1. Diku-Family Codebases Modernized to C++

These share RotS's general lineage (pulse loop, rooms/mobs/objects, text/binary world & player formats) and show different strategies for moving legacy C servers to modern C++.

| Project | Repository | C++ Era / Stack | What to Study It For |
| :--- | :--- | :--- | :--- |
| **Xania** | [mattgodbolt/xania](https://github.com/mattgodbolt/xania) | Modern C++ (C++17/20), CMake | Incremental refactoring of a 1990s Merc/ROM codebase into idiomatic modern C++ (`std::string_view`, standard containers, safer value types, unit tests) without a ground-up rewrite. |
| **DreamLand** | [dreamland-mud/dreamland_code](https://github.com/dreamland-mud/dreamland_code) | C++17, modular plugins, Fenia scripting | Structuring a Diku/ROM derivative into a C++17 core library plus ~50 modular plugins and an embedded scripting layer. |
| **DurisMUD** | [Community-Duris/Duris](https://github.com/Community-Duris/Duris) | C++20, MySQL/MariaDB/Redis | Modernizing legacy Diku C `src/` routines to C++20 while retaining a classic `select()` pulse loop and adding relational/KV persistence backends. |
| **DikuMUD III** | [Seifert69/DikuMUD3](https://github.com/Seifert69/DikuMUD3) | Modern C++, Boost, OpenSSL, DIL scripting | Official C++ successor by original DikuMUD co-author Michael Seifert; reference for modern protocol layering (WebSockets, TLS/HTML) and DIL script separation. |
| **AFKMud** | [Arthmoor/AFKMud](https://github.com/Arthmoor/AFKMud) | C++ (SMAUG/Merc lineage) | Long-running conversion of stock C string/pointer handling (`strdup`, raw lists) to `std::string` and STL containers in a Diku-style world model. |
| **SmaugFUSS** | [Arthmoor/SmaugFUSS](https://github.com/Arthmoor/SmaugFUSS) | C++ (bug-fixed SMAUG continuation) | Minimal-divergence cleanup and warning/portability hardening of a classic Merc/SMAUG server. |
| **AwakeMUD** | [luciensadi/AwakeMUD](https://github.com/luciensadi/AwakeMUD) | C++ (CircleMUD/Diku lineage) | CircleMUD-descended codebase updated for modern C++ toolchains and non-medieval rule systems. |

---

## 2. Non-Diku Modern C++ Drivers

These separate the C++ runtime/driver from game logic, offering clean references for cross-platform builds, networking, and protocol boundaries.

| Project | Repository | C++ Era / Stack | What to Study It For |
| :--- | :--- | :--- | :--- |
| **FluffOS** | [fluffos/fluffos](https://github.com/fluffos/fluffos) | Modern C++, CMake, `libevent`, LPC | Cross-platform CMake build (Linux, macOS, Windows), clean OS/networking boundary (IPv6, TLS, WebSockets, UTF-8), and database driver isolation (SQLite, MySQL, PostgreSQL). |
| **TinyMUX** | [brazilofmux/tinymux](https://github.com/brazilofmux/tinymux) | C++17 | Long-lived MUSH server brought forward to C++17 with portability across Unix and Windows targets. |

---

## 3. Broader MUD / MU* Engine Landscape (Other Languages)

Useful context when comparing storage models, concurrency/event loops, protocol handling (GMCP/MSDP/WebSockets), or scripting boundaries across the wider ecosystem.

| Language / Stack | Notable Engines | Repositories | Notes |
| :--- | :--- | :--- | :--- |
| **C (Classic / Maintained)** | tbaMUD (CircleMUD), PennMUSH, LDMud, NakedMud (C + Python) | [tbamud/tbamud](https://github.com/tbamud/tbamud), [pennmush/pennmush](https://github.com/pennmush/pennmush), [ldmud/ldmud](https://github.com/ldmud/ldmud), [NakedMud/nakedmud](https://github.com/NakedMud/nakedmud) | Still powers a large share of live classic MUDs/MUSHes; tbaMUD is the closest maintained cousin to CircleMUD. NakedMud demonstrates embedding Python scripting over a lean C core. |
| **Python** | Evennia (Django + Twisted) | [evennia/evennia](https://github.com/evennia/evennia) | Leading framework for new MU* games; strong reference for account/session/character separation, SQL-backed persistence ("typeclasses"), and web-client integration. |
| **Java** | CoffeeMUD | [bozimmerman/CoffeeMud](https://github.com/bozimmerman/CoffeeMud) | Batteries-included OOP RPG server with extensive OLC, classes, crafting, and spells; cross-platform via the JVM. |
| **C# / .NET** | FutureMUD, WheelMUD | [LukeCunningham/FutureMUD](https://github.com/LukeCunningham/FutureMUD), [DavidRieman/WheelMUD](https://github.com/DavidRieman/WheelMUD) | Structured .NET engines; FutureMUD emphasizes deep simulation and roleplay systems, WheelMUD emphasizes modular framework design. |
| **JavaScript / TypeScript** | RanvierMUD (Node.js) | [RanvierMUD/ranviermud](https://github.com/RanvierMUD/ranviermud) | Event-driven, bundle/plugin architecture with YAML world definitions and modern client protocol hooks (GMCP/Telnet). |
| **Ruby** | AresMUSH (Ruby + Ember.js) | [AresMUSH/aresmush](https://github.com/AresMUSH/aresmush) | Modern RP-focused MUSH server with built-in web portal, wiki, and plugin system. |
| **Go** | GoMud | [GoMudEngine/GoMud](https://github.com/GoMudEngine/GoMud) | Goroutine-per-connection networking model and clean single-binary deployment. |
| **Rust** | mooR (LambdaMOO rewrite) | [timbran-project/moor](https://github.com/timbran-project/moor) | Memory-safe, high-concurrency rewrite of a classic programmable text-world runtime. |
| **Elixir (BEAM)** | ExVenture | [oestrich/ex_venture](https://github.com/oestrich/ex_venture) | Actor-model design mapping rooms, players, and NPCs onto lightweight Erlang/Elixir processes. |

---

## 4. Most Relevant References for RotS

1. **Incremental C-to-C++17 migration & testing:** Start with **Xania** (`mattgodbolt/xania`) for patterns on modernizing Diku-family structs, strings, and command/gameplay routines incrementally while keeping behavior pinned by tests.
2. **Cross-platform runtime & networking isolation:** Reference **FluffOS** (`fluffos/fluffos`) for CMake structure and clean platform abstraction layers across Linux, macOS, and Windows.
3. **Modular decomposition of a Diku derivative:** Reference **DreamLand** (`dreamland-mud/dreamland_code`) for splitting a monolithic Diku/ROM server into a core library and bounded subsystems.
4. **Account / session / web-client separation:** Reference **Evennia** (`evennia/evennia`) and **DikuMUD III** (`Seifert69/DikuMUD3`) when designing transport, protocol, or account-layer boundaries.
