# Repository Guidelines

## Priorities
The product is the live game server, which runs on Linux. When two goals conflict, the higher one wins:
1. The live server on Linux: stable, correct and fast for the people playing on it.
2. A development environment that matches the live server, so that what passes there holds on live.
3. Everything else: features, tools, cleanup.
4. Cross-platform support. It is welcome and worth keeping in mind, but the needs of production come first.

Cross-platform can mean two different things, so say which one you mean:
- Developing on another system: editing, building and testing from a Mac or Windows machine. The Docker setup is the shared way to do this. Other personal setups are fine too; each is looked after by the person who uses it.
- Hosting on another system: running a game server on something other than Linux, such as a test game on Windows. Improvements that help with this are welcome when they do not get in the way of the priorities above.

## Project Structure & Module Organization
- src/: C/C++ game server sources, headers, and build scripts (`Makefile`, `CMakeLists.txt`).
- src/<component>/: Portable component libraries, listed in `src/components/standalone.txt`. See "Component Libraries" below.
- bin/: Built server binary (`ageland`) and backup (`ageland~`).
- lib/: Runtime data (players, world, text, etc.); many subpaths are git-ignored.
- build/: CMake build artifacts and test scaffolding; not checked in.
- proxy/: Rust workspace member (`cargo` crate) for proxy/CLI utilities.
- release-notes/, game design docs/, code documentation/: Docs and release history.

## Component Libraries
- Before writing a helper, type or constant anywhere in `src/`, look for it in `src/components/CATALOG.md`. If a component offers it, include that component's public header instead of writing another copy, and declare the dependency: `PUBLIC_DEPENDS` or `PRIVATE_DEPENDS` in a component's `CMakeLists.txt`, or `DEPENDS` in the `src/components/legacy_*.cmake` that owns a server file. CI rejects an undeclared one. A component cannot depend on a higher layer or on server code.
- Each component hides one design decision, stated in its catalogue row. Add portable logic to the component whose sentence already covers it. If none does, propose a new component; do not reword a sentence to make the code fit. Code that needs the live server's types stays in the server files.
- Where the game still runs its own version of a rule ("Easily confused" in the catalogue), change the server code and the component's copy together.
- Keep a component's interface small and its decision private: callers should not need to know how it works, and a change to that decision should touch only that component.
- The catalogue's "Live server" column limits reuse in the running game. Do not call an "Offline" component, or a header of a "Partly" component that its row leaves out.
- Write component code and its tests in standard C++17 that builds on Linux, macOS and Windows. Only `net` and `crash_report` hold platform-specific code. Do not add exceptions; return an `outcome::Outcome`, and use the `std::filesystem` overloads that take a `std::error_code`. The only exceptions today are the `log_writer` and `crash_report` constructors, which may throw `std::system_error` when `std::thread` cannot start and are caught at the server boundary.
- To add a component or move code into one, follow `src/components/README.md`: "Before moving code in any migration phase" and "Adding a standalone component".
- When a server file starts to use a header or function from another group of server files, CI may ask you to record the link with a short reason. Its log has the line to add; see "Recording a new link between server files" in `src/components/README.md`.

## Planning & Scope
- When a GitHub issue exists for the work, it holds the scope: read it and its comments first, and link it from the pull request. If the scope changes, say so on the issue.
- Small changes need no issue; the pull request description is the record.
- Do not keep a shared status or feature-list file in the repository.

## Build, Test, and Development Commands
The game and its unit tests are 32-bit Linux programs, so pick the route that fits your machine. Native is the default. We recommend Docker when your machine can run it, because its image has the live server's Linux and compiler.

Native, on Linux with the 32-bit packages from the README's prerequisites (`make configure` stops with an error without them):
- Configure: `make configure` — generates the CMake build tree in `build/`. The first configure downloads GoogleTest; without network access, see README.md prerequisite 6.
- Bootstrap data: `make setup` — creates required runtime directories/files under `lib/`, `log/`, and `bin/`.
- Build: `make build` — compiles C/C++ sources to `bin/ageland`.
- Test: `make test` — builds and runs the GoogleTest-based C++ unit tests.
- Run: `make run` — builds and starts the server in the foreground on port 3791. Use any free port with `make run PORT=<n>`.
- Account smoke test: `make smoke-account` — builds the game and proxy and runs the account flow through the proxy. It needs world files and Rust. See "Testing Guidelines" for when to run it.
- Clean: `make clean` — removes build outputs from the configured tree.
- Raw CMake fallback: `cmake -S src -B build -DCMAKE_CXX_COMPILER=g++ && cmake --build build --target ageland`

Docker, recommended, and the route for a Mac or any machine without 32-bit support (details in `docs/BUILD.md`):
- `scripts/rots-docker.sh build` — builds the toolchain image, once and after a `Dockerfile` change.
- `scripts/rots-docker.sh compile` — compiles the server.
- `scripts/rots-docker.sh test` — builds and runs the unit tests; it passes GoogleTest flags through, such as `--gtest_filter=PlayerFinalize.*`.
- `scripts/rots-docker.sh boot` — compiles and starts the server on port 1024.

Either way:
- Starting the server needs world files in `lib/world/`, which are not in this repository. Compiling, unit tests and integration scenarios do not.
- Integration scenarios: `make integration PYTHON=.venv/bin/python GROUP=<name>` runs one group. Name the groups that cover your change: a change to a game `.cpp` file selects none by itself, in `make integration-changed` or in CI. To have CI run a group, put `@integration-test-<group>` in the pull request description. Setup and full syntax are in `tests/integration/README.md`.
- Component libraries (`src/components/standalone.txt`) also build and test on their own, natively on Linux, macOS or Windows: `cmake -S src/<component> -B build-native/<component>`, then build that tree and run `ctest` in it. See `src/components/README.md`.
- Rust proxy: `cargo build -p proxy` | `cargo test -p proxy` | `cargo run -p proxy -- --help`.

## Coding Style & Naming Conventions
- Formatter: `.clang-format` is the authority: WebKit style, 4-space indentation, no column limit. Format only the lines you changed: stage or commit them, then run `git clang-format $(git merge-base HEAD origin/<base branch>)`.
- Do not run `make format` or the `format` target on a change you will commit. They reformat thousands of lines you did not touch. CI does not check formatting.
- Filenames: lower_snake_case for `.cpp`/`.h` (e.g., `act_comm.cpp`, `protocol.h`).
- C/C++: functions/variables lower_snake_case; constants UPPER_SNAKE_CASE; types TitleCase where applicable.
- Rust (proxy): follow `rustfmt` defaults; module/file lowercase with underscores.

### New C++ code
These rules cover new code, new tests and the test helpers they use. Do not convert existing code in passing.
- Write standard C++17. The live server runs on Linux, and nobody needs a macOS or Windows build to contribute (see "Priorities" above).
- If a portable or cross-platform option is available without additional cost, prefer it, such as `std::filesystem`, `std::chrono` or `<fstream>` over a POSIX call. Do not make cross-platform concerns a blocker: Linux-specific code is fine when it is the better choice. Component libraries keep the stricter rule in "Component Libraries" above.
- Give every variable, parameter and function a name that says what it holds or does, such as `remaining_hours` or `variable_index`. `i` is fine as the counter of a short loop; otherwise avoid one- and two-letter names, and vague ones such as `tmp` and `data`.
- Prefer standard types (`std::string`, `std::string_view`, `std::array`, `std::vector`, `std::optional`) to raw buffers, and named constants to magic numbers.
- Write out a variable's type, so a reader can see what it holds without looking it up. Use `auto` only for an iterator, a lambda, a structured binding, a type already on the line (such as a cast or `std::make_unique<T>`), or a type that cannot be written. Range-based `for` loops spell out the element type too, where reasonable. In a loop over a map, prefer `const auto& [key, value]`; if you spell out the pair, write `const std::pair<const Key, Value>&`, because without the inner `const` every entry is copied.
- Say in the return type how a function can come back empty-handed, instead of returning `-1` or a `bool` with an output parameter:
  - `std::optional<Value>` when there may be no value and the caller does not need to know why, such as a lookup that finds nothing.
  - `rots::outcome::Outcome<Value, Error>` (`src/outcome/`) when the caller needs the reason, with an `enum class` that names each failure.
  - A function that finds a character, object or room still returns a pointer, null when there is none.
  - Check either one before reading it, and never ignore a failure.
- Brace every block and put one statement on a line.
- Example: `src/protocol.h`, `src/protocol.cpp` and their tests.

## Testing Guidelines
- Component libraries keep their tests in `src/<component>/tests/`, listed under `TESTS` in the component's `CMakeLists.txt` (`net` lists its own in `src/net/tests/CMakeLists.txt`).
- Bug fixes, in this order. If someone only wants to discuss a bug, investigate and report without changing code.
  1. Find the cause, and confirm that a fix is wanted if nobody has asked for one.
  2. Write a unit or integration test that fails because of the bug, and see it fail.
  3. Fix the bug and see the test pass.
- Changes to current gameplay, or to anything else a player, builder or client can observe:
  1. Before the change, write a test that passes on today's behaviour, unless one already exists. This is the legacy test.
  2. Make the change, and add a test for the new behaviour.
  3. Keep the legacy test as the record of the old behaviour. In an integration scenario, mark it as a strict expected failure (the `rots-integration-scenario` skill, "Decide the pin"). In GoogleTest, turn it into a check that the old result no longer happens, with a name that says what it was, such as `SummonDistanceBonusIsNotTheXorFormula`. Never use `DISABLED_`.
- Refactors that should not change behaviour:
  1. Before the refactor, make sure tests pin what the code does today, odd cases included. Write any that are missing against the unchanged code, see them pass, and commit them first. For a large refactor, give them their own pull request.
  2. Refactor without editing those tests, and keep them passing on every commit. If one has to change because it checked an internal detail, say which and why in the pull request.
  3. Leave odd behaviour the tests reveal as it is, and fix it in a separate change.
  - Example: the `protocol.cpp` rewrite (#606), checked by the tests added before it (#605).
- Crash and memory-safety fixes need no legacy test. Changes only to comments, formatting or documentation need no test. When a test is not practical, say why in the pull request and add the next-best automated coverage.
- Unit or integration: a rule inside one function, on state a fixture can build, is a GoogleTest test in `src/tests/`, or in the component's own tests. Behaviour that needs a running server (commands, messages, several characters online, game time) is a scenario under `tests/integration/`; follow the `rots-integration-scenario` skill (`.agents/skills/rots-integration-scenario/SKILL.md`), which also covers extending the harness.
- Run the unit tests before opening a pull request, by either route above, and list what you ran.
- Before opening a pull request that changes C++ in `src/`, run `python3 scripts/copied_functions.py` from the repository root. It needs Python 3.10 or newer and nothing else, and takes seconds. It reads all C++ under `src/` except `tests` folders, and fails when a function repeats the body of one in another file: give the function one home instead of recording the copy. It also fails when you remove, move or edit a copy that is already recorded: then run it with `--update` and review the diff. CI runs it before the build, and that job builds and tests nothing when it fails. See "Copied and conflicting functions" in `src/components/README.md`.
- New code: add tests when the surrounding module supports them. Look past the happy path: malformed input, rollback and error paths, unproven assumptions, and assertions too weak to catch a realistic regression.
- Account, login or authentication changes, in a component or in the server files: also run `make smoke-account`. CI has no world files, so it skips this step, and a green run does not mean it passed. Without world files or Rust, or on the Docker route, run the account scenarios instead (`make integration PYTHON=.venv/bin/python GROUP="account_login or account_menu"`). They use the shipped server but not the proxy, so say in the pull request that the proxy was not tested.
- Changes players can see: also try them on a running server when you can. Other changes need no manual server check.
- C/C++ test style: prefer behavior-oriented GoogleTest names that read clearly in CTest output, such as `ReturnsConfiguredWeaponType` instead of terse names like `WeaponType`. Use readable assertions like `EXPECT_TRUE` when appropriate, and add concise failure messages that explain the expectation and include important domain values when a failure would otherwise be cryptic.
- Do not modify production code solely to accommodate tests. Prefer test fixtures, helper builders, dependency-free coverage, and existing public behavior. Only introduce a production seam for testability when it is also a legitimate design improvement, and call that out explicitly.
- Rust: write unit/integration tests in `proxy/`; run with `cargo test -p proxy` and keep coverage reasonable.
- Memory checks: a pull request that fixes a memory error, or changes how memory is owned or freed (`free_char`/`free_obj`/`extract_*`, `new`/`delete`, containers keyed by pointer, buffer or string copies), names the tests that prove it in its description so the `ASan` workflow runs them under AddressSanitizer: `@asan-test-unit=<gtest filter>` for unit tests and `@asan-test-scenario=<file>::<test>` for scenarios, each repeatable. Many of these tests only fail under ASan. Do not write the token syntax anywhere else in a description, even in backticks: every token outside an HTML comment is read as a real one. Use `@asan-test-all` only when asked, since it uses about 9 runners on every push. Full syntax: `tests/integration/README.md`, "Memory checks on request (ASan)".

## Review Workflow
- Get one independent review, from a person or a separate agent, before finalizing a change to login or accounts, saved files, memory ownership, or how input from the network is handled. Other changes need none beyond the normal pull request review.
- Give the reviewer the diff and its context. Ask for findings first, with severity, file references and concrete recommendations, covering correctness, regressions, test quality and security.
- Address each finding, or say in the pull request why it is deferred. Repeat the review only when the fixes change the approach.
- Which agents or tools you review with, beyond this, is your own choice and belongs in your own settings.

## Commit & Pull Request Guidelines
- Commits: concise, imperative subject (<=72 chars). Reference issues/PRs, e.g., "ranger: fix stun timing (#255)".
- Scope small, logically grouped changes; include short body for context when needed.
- PRs: follow `.github/pull_request_template.md`. Describe changes, link any issue, list validation steps (build/run commands), and note data/world impacts. Include logs/screens where useful.
- Do not commit generated binaries or runtime data (`bin/`, `build/`, many `lib/` paths are git-ignored).

## Security & Configuration
- World files live in a separate repo; keep `lib/world/` and player data out of commits.
- Never check in PII or live server logs (`log/`). Use local testing accounts and sanitized samples.
