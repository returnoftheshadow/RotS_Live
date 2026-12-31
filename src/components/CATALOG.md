# Component catalogue

Look here before writing a helper, type or constant anywhere in `src/`. Each component hides one
design decision, and its row names that decision. Public headers are in
`src/<component>/include/rots/<component>/`. Its `CMakeLists.txt` declares its layer and
dependencies.

**Live server** says what the running game may call today:

- **Yes**: the game uses it.
- **Partly**: the game uses only the headers named.
- **Types**: plain values the game meets through other components.
- **Offline**: only `rotstool` and tests use it. Do not call it from the game. Connecting it is a
  migration step of its own, described in [the migration notes](README.md).

## Text, values and results

| Component | Responsibility | Look here for | Live server |
| --- | --- | --- | --- |
| `text_formatting` | Decides how ASCII text is classified and compared, how typed words are split, and how numbers and times are worded. | Letter case, digit and whitespace tests, trimming and case-blind comparison (`ascii.h`), `N.keyword` and `all.` arguments, the next word of a line, fill words, ordinals, the `time` report | Yes |
| `typed_commands` | Decides how a typed line becomes a command number and the text its handler gets. | The game's command names, splitting a typed line, the `'` `;` `,` `/` shortcuts, the word a social is looked up by | Yes |
| `json` | Decides which JSON the game's files may contain and how it is read and written. | `JsonReader`, escaping, quoting, integer text, hex digits | Yes |
| `bit_flags` | Decides how flag bits are tested, changed and named as text. | `is_set`, `set_bit`, `format_bitflags` | Yes |
| `color_palette` | Decides how colour codes and colour settings become escape sequences. | Shorthand and cube codes, colour slots, nearest ANSI colour | Yes |
| `domain_ids` | Decides which record numbers may be mixed, by giving each kind its own type. | `PersistentId`, `ConnectionId`, `RoomVnum` | Types |
| `outcome` | Decides how an operation reports success or failure without exceptions. | `Outcome`, `Status`, `ErrorCategory` | Yes |
| `intrusive_lists` | Decides how linked game structs are walked, linked and unlinked safely. | `each`, `each_removable`, `IntrusiveList` | Yes |

## Time, chance and the outside world

| Component | Responsibility | Look here for | Live server |
| --- | --- | --- | --- |
| `clocks` | Decides how time is read and measured, and how often the crash-save runs. | `Clock`, `WorldClock`, `LapTimer`, the crash-save timer | Yes |
| `pulse_timing` | Decides how the time a game pulse takes is counted, what makes it slow or a hang, and how the performance timer's figures are worded. | Pulse steps and totals, the 99% figure, `PERF:` lines for pulses, late wake-ups and the network, history rows, the `perf` and `perf days` screens, which script is running | Yes |
| `dice` | Decides where random draws come from, so game rules can run from a fixed seed. | `RandomSource`, seeded and `std::rand` streams | Yes |
| `net` | Decides how each platform's sockets behave the same to the game. | Listening, reading, writing, socket errors, a connection's round-trip time | Yes |
| `diagnostic_log` | Decides how a library reports a problem without knowing where logs go. | `DiagnosticLogger`, `NullLogger`, `ScopedLogOnce` | Yes |
| `log_writer` | Decides how log lines reach a slow disk in order without making the game wait. | `LogWriter`, `LogDestination`, the server log and `last_cmds` as destinations, how much may wait and what is dropped | Yes |
| `crash_report` | Decides how a crashing program reports where it stopped, and how it is ended when it gets stuck. | The signal and call list on standard error, `CrashWatchdog` | Yes |
| `boot_options` | Decides which boot options exist, their limits and defaults, and when the daily reboot they set is due. | Number and text option keys, ranges, which changes wait for a reboot, parsing the options file, minutes until the reboot | Yes |

## Game rules

| Component | Responsibility | Look here for | Live server |
| --- | --- | --- | --- |
| `class_catalog` | Decides the facts and formulas for races, classes and profession points, and holds a tested copy of the server's skill table. | Race numbers and traits, creation points, standard classes, skill names and levels | Partly: all but `skill_catalog.h` |
| `equipment_ratings` | Decides how a weapon's or a piece of armour's numbers become its damage, speed, absorption and kind of hit. | Weapon damage in tenths, swing speed and the attack energy it gives, armour absorption, a weapon type's attack number | Yes |
| `character_creation` | Decides how abilities are rolled and raised and what a character's levels, abilities and practice give it, and reproduces the server's starting records and level gains outside the server. | Ability rolls and rises, maximum hit points, mana and moves, practice sessions, skill knowledge, experience per level, starting records, level gains | Partly: `ability_rolls.h`, `experience.h`, `maximum_pools.h`, `practice_sessions.h`, `skill_knowledge.h`, `stat_rise.h` |
| `roster_order` | Decides which of an account's characters a roster shows, and in what order. | Roster sorting, filters, a race's side | Yes |
| `account_domain` | Decides the rules of accounts: acceptable names and passwords, mailed codes, record changes, mail wording and password hashing. | Identity rules, code limits, account mails, `AccountService`, `PasswordHasher` | Partly: `account_changes.h`, `account_emails.h`, `code_answers.h`, `identity_rules.h`, `mailed_code.h` |

## Saved data

| Component | Responsibility | Look here for | Live server |
| --- | --- | --- | --- |
| `storage_keys` | Decides how a player's or account's name becomes a stored key, folder and file name. | Normalized names, the `A-E` to `ZZZ` folders, saved-file endings, reading `name.level.race.id.time.flags`, names every system can store | Yes |
| `persistence_dto` | Decides which fields each saved record holds, whatever the file format. | Account, character, object, board, mail and world records, and the `Result` and `CodecError` their codecs return | Types |
| `persistence_codec` | Decides how accounts, characters and their belongings become JSON files and back without losing what the file already held. | Account, character, gear, vault, exploit and claim codecs (`player_codec.h`), the saved names of flags and colour slots (`saved_names.h`) | Offline |
| `legacy_player_codec` | Decides how old player files are read and what can be rescued from damaged ones. | Version 1 text saves, binary object and exploit saves, legacy passwords, the player ID in a damaged save | Offline |
| `staff_codecs` | Decides how bans, boards, mail and kill records become file bytes and back, in the old formats and the new one. | The four codecs, their size limits, why a file was refused and where, the board list and its web pages | Offline |
| `old_enchantments` | Decides which weapons saved before enchantments were recorded carry the enchant weapon spell. | `find_old_enchantment` | Yes |
| `world_codecs` | Decides how authored world files become records and back without losing a byte. | Parsing and editing rooms, mobiles, objects, zones, shops, scripts and programs | Offline |
| `storage_ports` | Decides what callers may ask of saved data, whatever stores it. | Store interfaces, `TransactionCoordinator`, `StoreError`, `ScanProblem` (a saved record that was set aside) | Offline |
| `storage_fs` | Decides how records are kept on disk: where they live, how a batch is published or undone, and how old player data is imported and numbered. | `AtomicFileStore`, file paths, player import planning, `PlayerIdCounter`, `find_used_player_ids`, `scan_player_roster` (names and IDs a lib already uses) | Offline |
| `character_repository` | Decides how a player's roster, character, belongings, vault and history stay in agreement. | Loading and committing a whole player, lookup by name, taken names and IDs, the damaged records that staff must see | Offline |
| `world_catalog` | Decides how authored world records become one compiled world under the server's boot rules. | `WorldCompiler`, `WorldCatalog`, `PrototypeCatalog` | Offline |
| `catalog_exporters` | Decides how objects are chosen, grouped into catalogue tables and written as web pages. | Object tables, their selection and progress | Yes |
| `legacy_archive` | Decides how a character's retired or replaced files are kept and brought back. | Archive bundles, restoring them | Yes |

## Easily confused

- **Rules the game still runs itself:** the skill table, level gains, new-character setup and the
  board list each have a copy in a component. Change the server and the copy together, until
  [the step that removes one](#copied-game-rules) is done. A new skill also needs its saved name in
  `persistence_codec`.
- **Logging:** a component reports a problem through the `diagnostic_log::DiagnosticLogger` it is
  given, and never knows where the line goes. Server code calls `log()` or `mudlog()`, which write
  through `server_log.h`. `log_writer` only gets those lines to the disk, so call it from
  `server_log.cpp` alone. `crash_report` is for signal handlers, which may not use any of the others.
- **Commands:** a new command needs its name in `typed_commands/input_command_list.h` and its
  `COMMANDO` row, with the same number, in `interpre.cpp`.
- **Secrets:** never draw a mailed code, reset code, salt or token from `dice`, `rand()` or a
  `<random>` engine such as `std::mt19937`, because their output can be predicted. The game's codes
  and salts come from the operating system in `account_management_identity.cpp`. A service takes codes
  through `account_domain::SecretSource`.
- **Skill knowledge:** the server stores it in one byte, so a value below 0 wraps: -5 is 251.
  `skill_knowledge.h` returns that stored value to every caller.
- **Randomness and time in game rules:** take a `dice::RandomSource&` for draws and the current
  time as a parameter in Unix seconds. Use a `clocks::Clock&` to measure elapsed time. Do not call
  `rand()` or read the system clock inside a rule.
- **Names and emails:** `account_domain/identity_rules.h` checks account names, emails, passwords
  and the names of existing characters. A name somebody chooses must also pass
  `new_character_name_refusal` (`new_character_names.h`), which sets shorter limits and refuses
  filler words and forbidden words. `storage_keys/identity.h`
  makes and checks stored keys, and gives no reasons.
- **Player IDs:** the game gives out one above the highest in the player index or in
  `misc/highest_player_id` (`player_id_record.h`). `PlayerIdCounter` in
  `storage_fs` hands them out for the offline store from the same file, by that record alone. It
  gives out none while the record is missing or damaged, so the host first raises it to what
  `find_used_player_ids` finds. Change the file's format or range in both places together.
- **Flag tests:** `utils::is_set` is true only when every bit of the mask is set. The game's
  `IS_SET` is true when any bit is, so they are not interchangeable.
- **Letter case and digits:** use `text_formatting/ascii.h`. `json` does not depend on
  `text_formatting`, so it has its own digit test.
- **Player file names:** readers differ on purpose. The game accepts `bob..5.3.77.12` and the
  importers refuse it. `parse_player_file_name` reports the facts, and each caller decides.
- **Device names:** `storage_fs` refuses the names that `storage_keys` counts as devices, unless
  the store is opened with `KeyRules::GAME_FOLDERS`.
  `legacy_archive` stores them with a `u-` prefix, and also reads the ones it once stored without it.
- **Whitespace:** use `is_space` and `trim` in `ascii.h`. The two tests in `json_text.h` are JSON's
  own rules.
- **Failures:** return an `outcome::Outcome`. Stores report a `StoreError`, the player and
  operational codecs a `CodecError`, and `world_codecs` a `Problem` with a byte offset.

## Copied game rules

Players get the server's version of each rule below. Only `rotstool`, the offline libraries and
tests use the copy, apart from a few skill numbers and level limits in `skill_catalog.h` that the
shared functions below read.

| Rule | What players get today | The copy | What must happen before one goes |
| --- | --- | --- | --- |
| Skill table: names, professions, levels, difficulty, and the specialization names | `skills[]` and `specialize_name[]` in `consts.cpp`. `recalc_skills()` in `spec_pro.cpp` reads `skills[]`. | `skill_catalog.h` | The server reads those values from `skill_catalog.h`. `skills[]` then keeps only what the catalogue lacks: the spell functions and the casting settings, such as mana cost and targets. |
| Level gains: the order of the steps, and what each one changes | `gain_exp_regardless()` and `advance_mini_level()` in `limits.cpp`; `advance_level()`, `advance_level_prof()` and `recalc_abilities()` in `profs.cpp` | `advance_to_level()` and the functions beside it in `character_progression.h` | The component offers one step that works on plain values and reports what was gained. The server calls it and keeps the messages, exploit records and saves. `advance_to_level()` repeats the same step. |
| New characters: starting pools, gold, conditions, preferences and titles | `init_char()` in `db.cpp`; `do_start()` and `finalize_new_character_start_state()` in `limits.cpp` | `CharacterInitializer` in `character_initializer.h` | The server creates characters through `CharacterInitializer` and copies the record into its own structs. The rule for the first player ever stays in the server. `do_start()` also starts existing level 0 characters, at login and in `do_advance()`, so those need the new path too. |
| Board list: object numbers, file names, titles and sizes | `init_boards()` in `boards.cpp` | `board_catalog()` in `board_codec.h` | `init_boards()` builds its boards from `board_catalog()` and adds the read, write and remove levels, which only the server has. |

The server already shares part of these rules. It includes neither `character_progression.h` nor
`character_initializer.h`, but both sides call the same functions for experience per level, ability
rolls and rises, maximum pools, practice sessions and skill knowledge. The server passes those
functions its own readings, including the skill values from `skills[]`.

These tests fail when a pair drifts apart:

- **Skill table:** `RotstoolFixtureMaker.MatchesLegacySkillAndSpecializationTablesCompletely`.
  `SavedNames.EverySkillSlotHasTheSameNameInTheCodecAndTheServer` covers the saved names.
- **Level gains:** `RotstoolFixtureMaker.MatchesLegacyProgressionAcrossSeedsRacesAndHighLevels`, and
  `MatchesLegacyRecalcSkillsAcrossAll256Slots` for the knowledge that follows.
- **New characters:** the `CharacterCreationParity` and `IntroducedCharacterParity` suites.
- **Board list:** `LegacyBoard.RegistersAllBoardNamesTitlesAndCapacitiesInCursorOrder`.
