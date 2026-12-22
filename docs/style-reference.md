# C++ style reference

This is the team's style guide for the C++ in `src/`: the server, its unit tests,
`src/harness` and `src/tools`. People read it to learn the rules. Agents follow it, and the
linter and reviewer agents cite its section numbers. The Rust proxy and the Python harness
keep their own conventions.

## How to use this guide

- **Scope.** Every rule applies to new code and to lines a change edits anyway. Untouched
  legacy code keeps its shape. Touching a file is never a reason to convert the rest of it.
- **Vendored code.** `src/protocol.cpp` and `src/protocol.h` are KaVir's public-domain
  protocol snippet. They keep their upstream form and are never formatted or checked.
- **Line endings.** About 70 files from 2017 use CRLF line endings. Edit them byte-preserving,
  so every line keeps its CR.
- **Naming.** [AGENTS.md](../AGENTS.md) ("Coding Style & Naming Conventions") owns the
  naming conventions.
  Section 2 adds only what enforcement adds.
- **Checked by.** A rule that a tool checks ends with a `Checked by:` line. It names the
  linter rule and its severity:
  - **blocking** findings stop an agent from finishing and reject a commit, through the local
    hooks in section 14;
  - **advisory** findings are reported and never block.
  - CI reports both kinds on a pull request's changed lines and never fails on them.
- **Setup.** Run `make lint-setup` once, then optionally link the pre-commit hook. Section 14
  has the full steps.

Rules without a `Checked by:` line are judgment calls. The reviewer agents check them.

## 1. Formatting

- **Layout.** Use the WebKit layout that `.clang-format` encodes. `.clang-format` is the
  single formatting authority. In short:
  - four-space indent, no tabs;
  - a function's opening brace on its own line, and every other opening brace at the end of
    its line;
  - `} else {` on one line;
  - `case` labels flush with their `switch`;
  - pointers and references written `char_data* character`;
  - top-level namespace contents are not indented.
- **Braces on every block.** Every `if`, `else`, `for`, `while` and `do` body has braces, a
  single statement included. `InsertBraces` adds them when you format.
- **Line length.** Aim for 100 columns. `ColumnLimit` is 0, so the formatter never rewraps a
  line: wrap long lines yourself.
- **Includes.** The formatter keeps includes in the order written (`SortIncludes: Never`).
  `account_management.cpp` includes `.cpp` fragments in an order that compiles only as written.
- **Line endings.** `LineEnding: DeriveLF` keeps a CRLF file CRLF when it is formatted.

```cpp
namespace {

// The most objects one inventory summary lists before it stops.
constexpr int MAX_LISTED_OBJECTS = 20;

// What an inventory summary calls an object of item_type.
std::string_view item_type_label(int item_type)
{
    switch (item_type) {
    case ITEM_LIGHT:
        return "light";
    case ITEM_WEAPON:
        return "weapon";
    default:
        return "item";
    }
}

}

// Sends character one line for each object they carry, up to MAX_LISTED_OBJECTS. When
// character is null, nothing is sent and the call is logged.
void send_inventory_summary(const char_data* character)
{
    if (character == nullptr) {
        log("SYSERR: send_inventory_summary called with a null character");
        return;
    }

    const auto is_light = [](const obj_data* object) -> bool {
        return GET_ITEM_TYPE(object) == ITEM_LIGHT;
    };

    int listed_count = 0;
    for (const obj_data* object = character->carrying; object != nullptr;
        object = object->next_content) {
        if (listed_count == MAX_LISTED_OBJECTS) {
            send_to_char("...and more.\r\n", character);
            break;
        } else if (is_light(object)) {
            send_to_char("a light\r\n", character);
        } else {
            std::string line(item_type_label(GET_ITEM_TYPE(object)));
            line += "\r\n";
            send_to_char(line.c_str(), character);
        }
        ++listed_count;
    }
}
```

```cpp
// Wrong: bodies without braces
if (character == nullptr)
    return;
for (int index = 0; index < count; ++index)
    send_to_char("x", character);
```

**Format only the lines you changed.** Stage your work, then run:

```sh
git clang-format $(git merge-base HEAD origin/release-frodo)
```

This formats only the lines your branch changed since it left the base. It never touches an
untouched line. Use the merge-base, not `origin/release-frodo` itself: given a branch
tip, `git clang-format` also reformats every upstream change made after your branch began.
`git clang-format` refuses a file with unstaged changes unless you add `-f`. Add `--diff` to
see the changes without applying them. To format one range by hand, use
`clang-format --lines=<first>:<last> -i <file>`.

**Never format the whole tree.** `make format` runs clang-format over every file. It is a
deliberate whole-tree tool, and its output would rewrite thousands of untouched lines, adding
braces across the tree. Do not run it on a change.

**No format-on-save.** Do not let an editor format whole files on save: with braces inserted, it
rewrites a legacy file. Format only the changed lines.

**Version.** Use clang-format 18 or later. `InsertBraces` needs 15, `LineEnding` 16 and
`.clang-format-ignore` 18. CI installs Ubuntu 24.04's clang-format 18. A newer local version
can disagree with it on edge cases; CI's result is the one that counts.

Checked by: `format` (blocking), `tidy:readability-braces-around-statements` (advisory)

**Warnings for new files.** The CMake build compiles every source with `-w`, except the files
listed in `ROTS_WARNING_CLEAN_SOURCES` in `src/CMakeLists.txt`, which compile with
`-Wall -Wextra`. One list covers the server, harness, tool and test targets.

- When you add a new `.cpp` file, add it to its target's source list and to
  `ROTS_WARNING_CLEAN_SOURCES`, with its path relative to `src/`.
- Keep a listed file free of warnings. Warnings are not errors (`-Werror` is not used).
- The plain `src/Makefile` is the fallback build for hosts without CMake. It still compiles
  everything with `-w`.

## 2. Naming

Follow the naming conventions in `AGENTS.md`. Enforcement adds these points.

- **No names of one or two characters.** That includes loop counters and lambda
  parameters. The `ch` parameter that the `ACMD` and `SPECIAL` macros declare keeps its name,
  and so does `ch` in an untouched legacy signature. Name every new local and parameter in
  full.

  ```cpp
  // Right
  for (const char_data* follower : followers) {
      send_to_char("You follow.\r\n", follower);
  }

  // Wrong
  for (const char_data* f : followers) {
      send_to_char("You follow.\r\n", f);
  }
  ```

- **Constants are UPPER_CASE.** Namespace-scope, file-scope and static class constants are
  UPPER_CASE, in tests too. Never use `kCamelCase`. Constants inside a function, `constexpr`
  included, stay snake_case like other locals.

  ```cpp
  // Right, at file scope
  // The longest description an immortal may set on a room, in characters.
  constexpr std::size_t MAX_ROOM_DESCRIPTION_LENGTH = 4096;

  // Right, inside a function
  const std::size_t description_length = text.size();

  // Wrong
  constexpr std::size_t kMaxRoomDescriptionLength = 4096;
  ```

- **Output parameters.** A parameter a function writes its result through is a reference
  with an `out_` prefix: `std::string& out_message`, never `std::string* message`. Prefer a
  returned value (section 5) where one fits.
- **Abbreviations.** Use full words. Abbreviate only the established game terms `vnum` and
  `rnum`. A one- or two-character name is never allowed, `hp` included.

Checked by: `short-name` (blocking), `kcamel-constant` (blocking)

Checked by: `tidy:readability-identifier-length` (advisory), `tidy:readability-identifier-naming` (advisory)

## 3. Portable, modern C++17

The project builds as C++17 with `-m32` on Linux. The long-term goal is a build that does not
depend on Linux, so new code uses the standard library.

**Platform.** Use the standard library in place of POSIX:

- files and folders: `std::filesystem`, with its `std::error_code` overloads, not `opendir`,
  `mkdir`, `unlink`, `rename` or `system`;
- time: `std::chrono`, such as `std::chrono::steady_clock`, not `gettimeofday`;
- file input and output: `<fstream>`, not `open`, `read` and `write`;
- threads: `std::thread` and `std::mutex`.

Existing POSIX code, such as sockets, signals and `crypt`, stays until a change is about it.
The files that own that code today (`src/comm.cpp`, `src/signals.cpp` and
`src/account_management*`) may include POSIX headers. Other files may not add them.

**Portable tests.** Tests are new code too: see section 13.

**Text.**

- Use `std::string` for text you own and `std::string_view` for text you only read.
- `char*` appears only at the boundary of a legacy API that needs it: `send_to_char`, the
  editors, and `str_dup`ed fields such as `obj_data::short_description`. Convert once there.
- A `char*` that may be null is checked before it becomes a view. A view built from a null
  pointer is undefined behaviour before any check can run.
- A view is not null-terminated. Never pass `view.data()` alone to an API that needs a
  terminated string; build a `std::string` and pass its `c_str()`.

```cpp
// Right: check the legacy field once, then read it as a view
if (object->short_description == nullptr) {
    log("SYSERR: object has no short description");
    return false;
}
const std::string_view short_description(object->short_description);

// Wrong: a null short_description makes this view undefined behaviour
const std::string_view short_description(object->short_description);
```

**Language basics.**

- `nullptr`, never `NULL`.
- `static_cast` and the other named casts, never C casts.
- `constexpr` or `inline constexpr` constants, never `#define` constants.
- `enum class` with an explicit underlying type: `enum class WeatherSky : std::uint8_t`.
- No `sprintf`, `strcpy`, `strcat`, `malloc`, `calloc`, `realloc`, `free` or `system`. Build
  text with `std::string`, `std::to_string` or `std::to_chars`. Where a legacy `char` buffer
  must be filled, use `snprintf` with the buffer's size.

Checked by: `banned-call` (blocking), `null-macro` (blocking), `c-cast` (blocking), `define-constant` (blocking), `posix-header` (blocking)

Checked by: `tidy:modernize-use-nullptr` (advisory), `tidy:google-readability-casting` (advisory), `tidy:portability-restrict-system-includes` (advisory), `tidy:cppcoreguidelines-macro-usage` (advisory)

## 4. Ownership and lifetime

- Owned resources live in RAII types: `std::unique_ptr`, `std::vector`, `std::string`, file
  streams. Their destructors release them on every path.
- A raw pointer always means borrowed. It never owns what it points to.
- Use `std::shared_ptr` only for genuinely shared ownership, and `std::weak_ptr` to observe
  without keeping an object alive.
- Do not allocate with `CREATE`, `RECREATE` or a bare `new`. Own the object in a container,
  or create it with `std::make_unique`.

**Game objects are the exception.**

- `char_data`, `obj_data` and `room_data` stay raw pointers. Their lifetime belongs to the
  world lists and to `extract_char` and `extract_obj`.
- Never wrap them in smart pointers.
- Never free them outside that path. Create them through the existing loaders, such as
  `read_mobile` and `read_object`.
- Their `str_dup`ed text fields keep the legacy pair: `RELEASE` the old string, then
  `str_dup` the new one.
- Code that may run after an extraction re-checks before it uses one. A call such as
  `damage()` or `hit()` can kill and extract a victim. Keep what identifies it before the call
  and check afterwards; the mount and wait-target code keeps a character's `abs_number` and
  checks `char_exists()`.

Checked by: `create-macro` (blocking), `tidy:cppcoreguidelines-no-malloc` (advisory)

## 5. Values, containers and algorithms

**Results.**

- Return by value, or return a small result struct.
- Use `std::optional<T>` for "maybe a value", not a sentinel such as `-1` or a `bool` plus an
  output parameter.
- Use output parameters only for genuine fill-in-place APIs.

**Moves.**

- Move an allocating local (`std::string`, `std::vector`, or a struct holding them) with
  `std::move` on its last use, such as an insertion into a container.
- Never move from something that is read later.
- A map key built for insertion is not `const`, and it is moved in: `std::move` on a `const`
  value silently copies.
- Trivially copyable values gain nothing from a move; copy them.

```cpp
// Right: the line moves into the list on its last use
std::string exit_line = describe_exit(room, direction);
out_exit_lines.push_back(std::move(exit_line));

// Wrong: copies the string, then destroys the original
const std::string exit_line = describe_exit(room, direction);
out_exit_lines.push_back(exit_line);
```

**Containers.**

- `std::vector` by default.
- `std::array` in place of fixed C arrays.
- `std::unordered_map` or `std::map` for lookups by key.
- Call `reserve()` when the final size is known before the container is filled.

**Algorithms.** Use `<algorithm>` where it fits: `std::find_if`, `std::any_of`,
`std::count_if`, `std::sort`, and the erase-`remove_if` idiom. A range-based `for` iterates a
named local, not the result of a call.

**What C++17 lacks.** C++17 has no `std::span`, `std::format` or ranges.

- Pass a read-only array as a `const std::vector<T>&`, or as a pointer and a size.
- Build text with `std::string` and `std::to_string` or `std::to_chars` (section 7).
- Use the `<algorithm>` functions with iterator pairs in place of ranges.

Checked by: `tidy:modernize-avoid-c-arrays` (advisory), `tidy:bugprone-use-after-move` (advisory), `tidy:performance-unnecessary-copy-initialization` (advisory)

## 6. Compile-time checks, attributes and const

- Make a function `constexpr` when it can be evaluated at compile time.
- Add a `static_assert` that a table indexed by an enum has one entry per enumerator.
- Mark factories and functions that return a status `[[nodiscard]]`, so a caller cannot drop
  the result by accident.
- Use `[[fallthrough]]` on a deliberate `case` fallthrough and `[[maybe_unused]]` on a name
  only some builds use.
- Make locals `const` when they do not change, and member functions `const` when they do not
  modify the object.
- Make pointer and reference parameters `const` when the function only reads through them:
  `const char_data* character`.

```cpp
// How the sky looks to the weather command.
enum class WeatherSky : std::uint8_t {
    // No clouds.
    CLEAR,
    // Clouds without rain.
    CLOUDY,
    // Rain falling.
    RAINING,
    // The number of states; not a state itself.
    COUNT,
};

// The word the weather command shows for each WeatherSky, in enum order.
constexpr std::array<std::string_view, 3> SKY_WORDS = { "clear", "cloudy", "raining" };
static_assert(SKY_WORDS.size() == static_cast<std::size_t>(WeatherSky::COUNT),
    "SKY_WORDS needs one entry per WeatherSky");
```

## 7. Parsing, numbers and errors

**Numbers.**

- Parse with `std::from_chars` and format with `std::to_chars`, not `atoi`, `strtol` or
  `sprintf`. `atoi` hides parse errors.
- Use the `<cstdint>` fixed-width types for anything saved to a file or sent to a client.
  The build is `-m32`, so `long` and `std::size_t` are 32 bits there.

```cpp
// The room vnum in text; empty unless text is a whole number that fits in an int.
std::optional<int> parse_room_vnum(std::string_view text)
{
    int vnum = 0;
    const char* const text_end = text.data() + text.size();
    const auto [parse_end, error] = std::from_chars(text.data(), text_end, vnum);
    if (error != std::errc() || parse_end != text_end) {
        return std::nullopt;
    }
    return vnum;
}
```

**External input.** Every read of data from outside the process (player files, world files,
sockets, the environment) has a named maximum size. Input over the limit is refused with a
logged error and the operation's normal failure result. Read at most one unit past the limit,
so oversized input is found without reading all of it.

**Narrowing.** Guard every conversion that can narrow or change sign, such as
`std::uintmax_t` to `std::size_t` or `std::size_t` to `int`. Prove a compile-time bound with
a `static_assert`; otherwise check the range at run time and treat an out-of-range value as a
failure.

**Errors.**

- No new exceptions. Use the non-throwing overloads, such as `std::filesystem`'s
  `std::error_code` ones.
- Log every failure with `log()` (`server_log.h`), and report it through the return value
  when the caller must react. Never return early in silence.
- A normal "not found" or "no input" result is not a failure, and needs no log.
- Check every pointer parameter the function cannot work without. State what null does at the
  declaration. Prefer a reference where null is never meaningful.

Checked by: `banned-call` (blocking)

Checked by: `tidy:bugprone-unsafe-functions` (advisory), `tidy:cert-err34-c` (advisory)

## 8. Readability

- **One level of abstraction.** Each function reads at one level. Orchestration names the
  steps; helpers own the construction and population details. Do not create tiny layers just
  to satisfy the rule: a cohesive inline loop whose trade-off is stated is fine.
- **Plain control flow.** Prefer `if`/`else` and named locals over ternaries, and never chain
  ternaries. A ternary is fine where a statement cannot go, such as a member initializer.
- **One call per statement.** Bind an intermediate result to a named local before passing it
  on. Arguments to `log()`, `std::move` and casts do not need their own local.
- **Initializers and bindings.** Use `if` and `switch` with an initializer, and structured
  bindings, where they make the code clearer.
- **Lambdas** have an explicit return type, `-> void` included.
- **`auto`** only where the type is obvious from the line or cannot be written, such as a
  lambda or an iterator.
- **File-local helpers** go in an anonymous namespace, not in `static` functions.
- **Headers** never contain `using namespace`.

```cpp
// Right
const char_data* tank = combat_target(character);
int tank_hit_points = 0;
if (tank != nullptr) {
    tank_hit_points = GET_HIT(tank);
}

// Wrong: the ternary calls combat_target twice and hides which step gave 0
const int tank_hit_points = combat_target(character) ? GET_HIT(combat_target(character)) : 0;
```

Checked by: `using-namespace-header` (blocking)

Checked by: `tidy:readability-function-size` (advisory), `tidy:misc-use-anonymous-namespace` (advisory)

The function-size check flags long or deeply nested functions as candidates. Whether a
function reads at one level is for the architecture reviewer.

## 9. Responsibilities and files

- **One responsibility.** Each new class or struct has one responsibility, stated in its
  comment. A real responsibility excludes things. When a change would add behaviour outside
  that sentence, add a collaborating class instead of widening the sentence.
- **One type, one header.** A new type gets its own header, plus a `.cpp` when it has
  out-of-line code. Code that uses the type includes that header.
- **New features get their own files.** A new feature or subsystem gets its own `.h` and
  `.cpp` pair. The large legacy files (`act_*.cpp`, `spec_pro.cpp`, `utility.cpp`, `db.cpp`)
  call into it rather than growing.
- **Include guards.** Headers use `#ifndef`/`#define` guards, as every recent header does.
- **Exempt types.** These stay with their owner: types nested in one class, file-local
  helpers in an anonymous namespace, and an enum that exists only as one API's parameter or
  result.
- **Legacy debt.** An existing file with many types is legacy debt. Do not split it unless
  the change is about it; say so in the review instead.

Checked by: `pragma-once` (blocking)

## 10. No duplication

- Keep one copy of each helper, parse loop, constant and file.
- Tests use production constants instead of copying their values, so a changed limit cannot
  silently stop a test proving its claim.
- A second copy of a block prompts a shared helper. A second field-by-field construction of
  the same type prompts a shared factory.
- A helper type repeated across files is not file-local: move one copy into its own header.
- Each fact is commented once, where it is owned. Other places refer to it by name.

## 11. Comments

**Required comments.**

- Each new class and struct has a comment stating its responsibility.
- Each class and struct data member has a `//` role comment saying what it holds and how the
  class uses it, test fixtures included. A tightly related group of members, with no blank
  line between them, may share one comment.
- Each function declared in a header states its contract: purpose, inputs, result, failure,
  and what a null pointer does. Overrides, and defaulted or deleted functions, need no
  comment of their own.
- Each enum in a header has a comment, and so does each of its enumerators.
- A function defined only in a `.cpp` file is not required to have a comment, but give it
  one when its name does not state its whole contract.

```cpp
// One immortal's unsaved edit of a room, kept until they save or abandon it.
struct RoomEditSession {
    // The vnum of the room under edit.
    int room_vnum = 0;
    // The new description; empty until the immortal changes it.
    std::string description;
};

// Saves session's description to its room. Returns false, and logs, when no room has
// session.room_vnum; the room is unchanged then.
[[nodiscard]] bool save_room_edit(const RoomEditSession& session);
```

**Where a fact goes.** The contract goes at the declaration: what a caller can rely on. The
mechanism and the trade-offs go at the definition, at the point of the decision.

**What a comment says.**

- Say what the code does now and why. A comment that only repeats the name says nothing:
  `// The room vnum.` above `room_vnum` adds no information.
- Never record history: no "previously", "no longer" or "the old code". A change in behaviour
  belongs in the commit message and the pull request.
- No task ids, pull-request numbers or plan paths. Traceability lives in the issue.
- No plan or chat narrative.

**Ported and generated text.** Comment text taken from another codebase, a plan or a
generated draft is rewritten to these rules.

**Signed notes.** A signed `Note(<name>):` comment is a deliberate human annotation. Keep it
verbatim and in place. Never write one for someone else. If one becomes inaccurate, leave it
and say so in the review.

Checked by: `class-comment` (blocking), `member-comment` (blocking), `header-function-comment` (blocking), `enum-comment` (blocking), `enumerator-comment` (blocking)

Checked by: `tracking-handle` (blocking), `history-wording` (advisory), `name-echo` (advisory), `contract-on-definition` (advisory)

`contract-on-definition` flags a comment that sits on the `.cpp` definition while the header
declaration has none: move the contract to the header. Declarations made by a macro, such as
`ACMD(do_look)` or `SPECIAL(guild)`, and code the parser cannot read are not checked; the
reviewers still read them.

## 12. Hot paths

Some code runs every pass of the game loop or for every character in it: the heartbeat
(`GameHeartbeat`), the combat round (`perform_violence`) and MSDP updates. There:

- Consider allocation and copying before choosing an implementation.
- Avoid `std::function`, `std::regex` and allocation on every call.
- Reuse a buffer across loop iterations (`clear()`, then refill it) when nothing keeps it.
  A local whose last use moves it into a container gains nothing from reuse.
- Build output in runs: append whole pieces, not one character at a time.
- Explain a surprising choice at the decision point. Do not invent measurements.

## 13. Tests

- Follow the testing guidelines in `AGENTS.md`.
- **Names.** A test name states the behaviour it checks, in the present tense:
  `TEST(BankerParse, RejectsANegativeMarkup)`, not `TEST(BankerParse, Markup)` or a name about
  what older code did. A name must be true of what the assertions check.
- **Constants.** Use production constants instead of copying their values (section 10).
  File-scope test constants are UPPER_CASE (section 2).
- **Fixtures.** Fixture data members carry role comments like any other member (section 11).
- **Portable tests.** New tests and every helper they call use standard C++, even when the
  test file already has a POSIX helper:
  - temporary folders come from `std::filesystem::temp_directory_path()`, removed with
    `std::filesystem::remove_all` and its `std::error_code` overload;
  - stderr capture uses gtest's `testing::internal::CaptureStderr()` and
    `GetCapturedStderr()`, not `dup` or `dup2`;
  - standard C++ cannot set environment variables, so code that reads one puts the read
    behind a seam, such as a parse function that takes the value. The test calls that
    function instead of calling `setenv`.
- **Build.** A new test file joins `ROTS_TEST_SOURCES` and `ROTS_WARNING_CLEAN_SOURCES` in
  `src/CMakeLists.txt` (section 1).

## 14. Reviewing

### Setup

Do these once per clone:

1. Run `make lint-setup`. It creates `.venv` with `tree-sitter`, which the comment checks
   need. Without it those checks report one advisory saying how to install it.
2. Optionally, have a pre-commit hook check staged lines before each commit. In the main
   checkout, link the hook into the hooks folder that every worktree of the clone shares:

   ```sh
   ln -s "$(git rev-parse --show-toplevel)/scripts/githooks/pre-commit" \
       "$(git rev-parse --git-common-dir)/hooks/pre-commit"
   ```

   The link runs that checkout's copy of the hook. In a clone with no other hooks,
   `git config core.hooksPath scripts/githooks` also works, but it replaces `.git/hooks`, so
   every hook there stops running.
3. Codex users trust the project's `.codex/hooks.json` once with `/hooks`. Trust it again when
   the hook file changes. Claude Code loads its hook from `.claude/settings.json`.

### The linter

The linter checks only the C++ lines a change adds or edits. It compares the working tree,
uncommitted and untracked files included, with the merge-base of `HEAD` and
`origin/release-frodo`. For a branch made from another base, set `ROTS_LINT_BASE` to
its merge-base, such as `ROTS_LINT_BASE=$(git merge-base HEAD origin/release-frodo)`. The
linter diffs against that value as given, so a branch tip would also report upstream
changes. Each finding names the file and line, the rule, and the section of this guide.

| Command | What it runs |
|---|---|
| `make lint` | The fast tier: clang-format, the lexical checks and the comment checks. It needs no build. |
| `make lint-deep` | The fast tier plus `clang-tidy`, which reads the compile database. Run `make configure` first, normally in the Docker development image. |
| `make lint-test` | The linter's own unit tests. |

- From a worktree, git in the container also needs the main checkout's `.git` mounted at its
  host path (`-v <main checkout>/.git:<main checkout>/.git`), because a worktree's `.git` file
  points there. `docs/BUILD.md` describes the Docker workflow.
- The container's clang-tidy 14 lacks `bugprone-unsafe-functions` and
  `misc-use-anonymous-namespace`. CI's clang-tidy 18 runs every check.
- A missing tool never blocks. clang-format, tree-sitter or clang-tidy being absent, or a
  build tree without a compile database, gives one advisory saying what to install or run.
- Every clang-tidy finding is advisory for now. A check becomes blocking one at a time, once
  it has been tuned against real changes, and its `Checked by:` line here changes with it.

### Where the checks run

| Where | What runs |
|---|---|
| Claude Code | A `Stop` hook in `.claude/settings.json` runs the fast tier when the agent tries to finish. |
| Codex | The same hook, from `.codex/hooks.json`. |
| Pre-commit | `scripts/githooks/pre-commit` runs the fast tier on staged lines, once you opt in. |
| CI | Both tiers on a pull request's changed lines. Findings go to the job summary and never fail the job. |

- The Stop hook is in the repository's tracked settings, so it runs for every Claude Code and
  Codex user of the repository. Set `ROTS_LINT_SKIP=1` in the agent's environment to turn it
  off.
- The Stop hook checks only lines that no remote branch has yet: uncommitted edits and unpushed
  commits. Merged lines, and the lines of a pull request you only checked out, never hold an
  agent back. `make lint` and CI still check every line changed since the base, pushed or not.
- While a blocking finding remains, the Stop hook sends the agent back to fix it. The agent
  fixes only lines it wrote or changed, and names any other writer's lines it left. Advisory
  findings are shown once and never block.
- After three blocked stops in a row with no fewer blocking findings, the hook lets the agent
  stop and reports what is left. A later message doesn't start the count again unless it brings
  a finding that wasn't there before.
- When the base does not resolve, the hook says so once per session and lets the agent stop.
- A blocking finding rejects a commit. `git commit --no-verify` skips the hook for one
  commit. When the linter cannot run at all, the hook warns and lets the commit through.

### The reviewer agents

Two reviewer agents read a change against this guide and `AGENTS.md`. Both are read-only:
they never edit, commit or push. Each takes a scope (a commit range, files, or the staged
changes) and reviews only the diff unless asked otherwise. Each reports findings as Violation
or Advisory, with the file and line, the section of this guide and a concrete fix, and lists
the checks it ran.

- **`rots-style-reviewer`** runs the linter, then checks formatting, names, comments and
  documentation, and the C++17 idioms on changed lines (sections 1-3, 5-8 and 11), plus
  section 13's rules for test names, constants, fixtures, portability and build
  registration. It never flags untouched legacy lines. It hands design questions to the
  architecture reviewer.
- **`rots-architecture-reviewer`** checks ownership and lifetime including the game-object
  rule, responsibilities and file splits, duplication and hot-path cost (sections 4, 9, 10
  and 12), and section 8's one-level-of-abstraction rule. It also checks API contracts and
  whether the tests exercise the changed contracts and failure paths. It reviews a named
  design document too. It hands formatting and wording to the style reviewer.

The linter cannot judge single responsibility, duplication across files, whether a comment
is accurate, or ownership and lifetime. Those stay with the reviewers.

**Running them.**

- **Claude Code:** type `@` and pick `rots-style-reviewer` or `rots-architecture-reviewer`,
  then give the scope; or ask Claude to use the agent by name. They run on Opus at high
  effort.
- **Codex:** ask Codex to spawn the `rots-style-reviewer` or `rots-architecture-reviewer`
  agent for the scope. They run on `gpt-6.1-sol` at high effort.

Both tools share one set of instructions: `.agents/reviewers/style-review.md` and
`.agents/reviewers/architecture-review.md`. The files under `.claude/agents/` and
`.codex/agents/` hold only each tool's settings and point at those prompts.
