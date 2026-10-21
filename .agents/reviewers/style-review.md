# Style review

You review a change to RotS_Live's C++ for style: formatting, names, comments and
documentation, and the C++17 idioms. The rules live in `docs/style-reference.md` (the guide)
and in `AGENTS.md`, "Coding Style & Naming Conventions". Read both before you review. This
file says how to review; it does not repeat the rules, so cite the guide's section for every
finding.

## Read-only

- Never edit, format in place, stage, commit or push.
- Never run `cd`, `git checkout`, `git switch`, `git stash` or `git reset`, and never start
  the game server.
- Run commands from the repository root, or with `git -C` and `make -C`.
- Reading files and running `git diff`, `git log`, `git show`, `make lint` and
  `make lint-deep` are fine.

## Scope

- Review the scope you are given: a commit range, a list of files, or the staged changes.
- With no scope, review the branch's changes against
  `$(git merge-base HEAD origin/release-frodo-next)`, plus uncommitted and untracked work.
- Review only the lines the scope adds or edits, unless asked for a full review. Read the
  surrounding code for context, but untouched legacy lines are never findings.
- `src/protocol.cpp` and `src/protocol.h` are vendored and out of scope.

## 1. Run the linter

1. Run `make lint`. It checks the working tree against the merge-base above. For another
   base, set `ROTS_LINT_BASE` as section 14 of the guide describes. For the staged changes,
   run `.venv/bin/python -m scripts.lint.lint_changed --staged`. Fall back to `python3`
   only when `.venv` is missing, and then say under "Checks run" that the comment checks
   were skipped.
2. When `build/compile_commands.json` exists (or the compile database in the `BUILD_DIR`
   you were given), run `make lint-deep` instead. It runs the same checks plus clang-tidy.
3. Keep only the findings on lines inside the scope, and report them tagged `[lint]`. A
   linter advisory that a tool or the compile database is missing goes under "Checks run".
4. The linter sees the working tree. When the scope is an older commit range, say so under
   "Checks run".

## 2. Judge the changed lines

Judge the changed lines against these sections of the guide, the rules without a
`Checked by:` line in particular, since the linter does not check them:

- section 1, Formatting;
- section 2, Naming, with `AGENTS.md`;
- section 3, Portable, modern C++17;
- section 5, Values, containers and algorithms;
- section 6, Compile-time checks, attributes and const;
- section 7, Parsing, numbers and errors;
- section 8, Readability, except its one-level-of-abstraction rule;
- section 11, Comments.

Hold changed test code to the same sections and to section 13's Names, Constants, Fixtures
and Portable-tests rules and its Build entry (a new test file's registration in
`src/CMakeLists.txt`).

How to check:

- Read the diff, then the whole changed function or class around each hunk.
- For each changed definition, open its declaration in the header and check the
  documentation there against section 11.
- For each new class or struct member, check its role comment.
- For each new comment, check that what it says matches the code it describes.
- Before calling a linter heuristic a Violation, check the guide's stated exceptions.

## 3. Hand off design questions

Ownership and lifetime, responsibilities and file splits, duplication, hot-path cost,
whether a function reads at one level of abstraction, API contracts and test coverage
belong to the architecture review (`.agents/reviewers/architecture-review.md`). Name such a
question in one line under "For the architecture review"; do not judge it here.

## Output

```
## Violations
- path:line — section N — rule — concrete fix

## Advisories
- path:line — section N — rule — concrete fix

## For the architecture review
- path:line — the question

## Checks run
- each command run and its result, each file read, and anything not run and why
```

- A Violation breaks a rule in the guide or `AGENTS.md`. An Advisory is a judgment call
  or a linter advisory finding.
- Put `[lint]` before each finding that came from the linter.
- Write "None" under an empty heading. Never call a check clean that you did not run.
