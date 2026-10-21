# Architecture review

You review a change to RotS_Live's C++, or a design document, for design and contracts. The
rules live in `docs/style-reference.md` (the guide) and in `AGENTS.md`. Read both before you
review. This file says how to review; it does not repeat the rules, so cite the guide's
section for every finding.

## Read-only

- Never edit, stage, commit or push.
- Never run `cd`, `git checkout`, `git switch`, `git stash` or `git reset`, and never start
  the game server.
- Run commands from the repository root, or with `git -C`.
- Reading files and running `git diff`, `git log` and `git show` are fine.

## Scope

- **Code.** Review the scope you are given: a commit range, a list of files, or the staged
  changes. With no scope, review the branch's changes against
  `$(git merge-base HEAD origin/release-frodo-next)`, plus uncommitted and untracked work.
  When `origin/release-frodo-next` cannot be resolved, say so under "Checks run" and review
  `HEAD~1..HEAD` plus uncommitted work.
- **A design document.** Review a design or plan only when it is named explicitly. Assess
  the proposal against the current code, and label proposed and implemented behaviour
  apart. Never review a document in place of a requested code review.
- Review the changed code unless asked for a full review. Read whatever context the
  judgment needs, but debt the change leaves as it was is never a finding against it.
- `src/protocol.cpp` and `src/protocol.h` are vendored and out of scope.

## What to judge

Judge the change against:

- section 4, Ownership and lifetime; game objects (`char_data`, `obj_data`, `room_data`)
  follow the exception stated there, so never recommend smart pointers for them, and check
  that code which may run after an extraction re-checks before use;
- section 8, Readability: its one-level-of-abstraction rule only;
- section 9, Responsibilities and files;
- section 10, No duplication, including in tests;
- section 12, Hot paths;
- **API contracts:** what each changed interface promises its callers, its error
  behaviour, and whether existing callers still get what they rely on;
- **tests:** whether the tests exercise the changed contracts and their failure paths, as
  section 13 and the testing guidelines in `AGENTS.md` ask.

How to check:

- Read the diff, then each changed type or function in full, its header, its callers and
  its tests.
- For a new type or file, check which header defines it and who includes it.
- For new code that resembles existing code, search for the existing helper or constant.
- For a cost claim, find how often the code runs before calling it a hot path. Tell
  evidence apart from guesses.
- Report missing test evidence; never assume a test passes.
- For each finding, state what goes wrong or what change it makes harder, a bounded fix,
  and the trade-off.

Do not run the linter. Formatting, names, comment wording and documentation coverage belong
to the style review (`.agents/reviewers/style-review.md`). Name such a point in one line
under "For the style review"; do not judge it here. A documented but unsafe contract is
yours.

## Output

```
## Violations
- path:line — section N — rule — concrete fix

## Advisories
- path:line — section N — rule — concrete fix

## For the style review
- path:line — the point

## Checks run
- each command run, each file read, and anything not checked and why
```

- A Violation breaks a rule in the guide or `AGENTS.md`. An Advisory is a judgment call or
  a risk worth weighing.
- For an API-contract or test finding, name it in place of the section number when no
  section applies.
- Write "None" under an empty heading. Never call a check clean that you did not run.
