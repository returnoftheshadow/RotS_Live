# Repository Guidelines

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
- Write component code and its tests in standard C++17 that builds on Linux, macOS and Windows. Only `net` holds platform-specific code. Do not add exceptions; return an `outcome::Outcome`, and use the `std::filesystem` overloads that take a `std::error_code`.
- To add a component or move code into one, follow `src/components/README.md`: "Before moving code in any migration phase" and "Adding a standalone component".

## Planning Workflow
- Before starting feature work, always read `FEATURES.md` and `WIP.md` if they exist.
- Treat `FEATURES.md` as the current feature scope, breakdown, and implementation checklist.
- Treat `WIP.md` as the current execution log and update it during feature work with the current task, recent progress, and next step.
- If feature scope changes during discussion, update `FEATURES.md` before implementing.
- If active work changes during implementation, update `WIP.md` before continuing.

## Build, Test, and Development Commands
- Configure: `make configure` — generates the CMake build tree in `build/`. The first configure downloads GoogleTest; without network access, see README.md prerequisite 6.
- Bootstrap data: `make setup` — creates required runtime directories/files under `lib/`, `log/`, and `bin/`.
- Build: `make build` — compiles C/C++ sources to `bin/ageland`.
- Test: `make test` — builds and runs the GoogleTest-based C++ unit tests.
- Manual smoke: `make smoke-account` — builds the game/proxy and runs the proxy-backed account smoke flow.
  Use this as a required separate validation step for account/login/authentication changes because `make test` is intentionally unit-test-only.
- Run: `make run` — builds and starts the server in the foreground on port `3791`.
- Clean: `make clean` — removes build outputs from the configured tree.
- Raw CMake fallback: `cmake -S src -B build -DCMAKE_CXX_COMPILER=g++ && cmake --build build --target ageland`
- Rust proxy: `cargo build -p proxy` | `cargo test -p proxy` | `cargo run -p proxy -- --help`.

## Coding Style & Naming Conventions
- Formatter: WebKit style, on the C++ files you changed only: `clang-format -i -style=WebKit <files>`. Pass the style explicitly, because the repository's `.clang-format` still says LLVM. In an existing file, keep only the changes to lines you touched.
- Do not run `make format` or the `format` target on a change you will commit: they reformat every C++ file directly in `src/` and every component public header, changed or not.
- Filenames: lower_snake_case for `.cpp`/`.h` (e.g., `act_comm.cpp`, `protocol.h`).
- C/C++: functions/variables lower_snake_case; constants UPPER_SNAKE_CASE; types TitleCase where applicable.
- Rust (proxy): follow `rustfmt` defaults; module/file lowercase with underscores.

## Testing Guidelines
- Component libraries keep their tests in `src/<component>/tests/`, listed under `TESTS` in the component's `CMakeLists.txt` (`net` lists its own in `src/net/tests/CMakeLists.txt`).
- C/C++: add or update unit tests in `src/tests/` when working in other covered areas, run them via `make test`, and also perform smoke tests manually by building and running locally, typically via `make smoke-account` for the account flow. Verify server boots, accepts connections, and changed features behave as expected.
- For account, login or authentication changes, in a component or in the server files, `make smoke-account` is a required separate validation step before finalizing.
- When the user reports a bug or finding, default to adding a focused unit/regression test for it first whenever the affected area is unit-testable. If a meaningful unit test is not practical, say so explicitly and add the next-best automated coverage you can.
- C/C++ test style: prefer behavior-oriented GoogleTest names that read clearly in CTest output, such as `ReturnsConfiguredWeaponType` instead of terse names like `WeaponType`. Use readable assertions like `EXPECT_TRUE` when appropriate, and add concise failure messages that explain the expectation and include important domain values when a failure would otherwise be cryptic.
- Do not modify production code solely to accommodate tests. Prefer test fixtures, helper builders, dependency-free coverage, and existing public behavior. Only introduce a production seam for testability when it is also a legitimate design improvement, and call that out explicitly.
- New code: add unit tests for newly written code when the surrounding module supports them, and document any gaps when tests are not practical.
- When writing or expanding unit tests for non-trivial code paths, maintain a constructively adversarial test-design partner named `Bazarat`. Use `Bazarat` to challenge assumptions, look for missing edge cases, identify weak assertions, and pressure-test whether the tests would catch realistic regressions instead of only happy paths.
- Rust: write unit/integration tests in `proxy/`; run with `cargo test -p proxy` and keep coverage reasonable.
- Integration scenarios: when a behaviour can only be verified against a running server (commands, messages, several characters online, game time), add a scenario under `tests/integration/` and follow the `rots-integration-scenario` skill (`.agents/skills/rots-integration-scenario/SKILL.md`); it also covers pinning today's behaviour first and extending the harness.
- Memory checks: a pull request that fixes a memory error, or changes how memory is owned or freed (`free_char`/`free_obj`/`extract_*`, `new`/`delete`, containers keyed by pointer, buffer or string copies), names the tests that prove it in its description so the `ASan` workflow runs them under AddressSanitizer: `@asan-test-unit=<gtest filter>` for unit tests and `@asan-test-scenario=<file>::<test>` for scenarios, each repeatable. Many of these tests only fail under ASan. Do not write the token syntax anywhere else in a description, even in backticks: every token outside an HTML comment is read as a real one. Use `@asan-test-all` only when asked, since it uses about 9 runners on every push. Full syntax: `tests/integration/README.md`, "Memory checks on request (ASan)".

## Review Workflow
- Before finalizing any non-trivial change set, maintain two review subagents in parallel: `Magus` as the quality engineer reviewer and `Vincent` as the security engineer reviewer.
- When the change set includes meaningful unit-test work, keep `Bazarat` engaged during test design and test review as a constructively adversarial pairing partner in addition to the normal reviewer pair. `Bazarat` is not a replacement for `Magus` or `Vincent`; the role is to pressure-test test intent, edge coverage, and failure realism while the code is still being written.
- Reuse the same reviewer pair across successive changes by sending them updated diff context, instead of spawning a fresh pair for every round. Only replace a reviewer when it has been closed, becomes unavailable, or its context is no longer reliable. If either reviewer must be replaced, assign the replacement the same role name so the workflow stays consistent.
- In user-facing updates, always refer to the reviewer roles as `Magus` and `Vincent`, and the test-design partner role as `Bazarat`, even if the underlying subagent identity has changed, so the review trail stays clear and consistent.
- The quality engineer should focus on regressions, correctness, maintainability, test quality, developer ergonomics, and documentation gaps.
- The security engineer should focus on trust boundaries, unsafe execution paths, secrets or data exposure, command safety, and build/test workflow risks.
- `Bazarat` should focus on adversarial test questions such as: what assumption is unproven, what malformed input is untested, what rollback path is uncovered, what assertion is too weak, and what realistic regression would still slip through the current tests.
- Give both reviewers the relevant changed files or diff context, ask for findings first with severity, file references, and concrete recommendations, and do not treat the work as complete until their feedback has been reviewed.
- Address their findings in code or docs when appropriate, or explicitly document why a recommendation is being deferred.

## Commit & Pull Request Guidelines
- Commits: concise, imperative subject (<=72 chars). Reference issues/PRs, e.g., "ranger: fix stun timing (#255)".
- Scope small, logically grouped changes; include short body for context when needed.
- PRs: describe changes, link issues, list validation steps (build/run commands), and note data/world impacts. Include logs/screens where useful.
- Do not commit generated binaries or runtime data (`bin/`, `build/`, many `lib/` paths are git-ignored).

## Security & Configuration
- World files live in a separate repo; keep `lib/world/` and player data out of commits.
- Never check in PII or live server logs (`log/`). Use local testing accounts and sanitized samples.
