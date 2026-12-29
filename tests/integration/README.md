# Integration harness

## What it is

Each scenario boots its own server on a throwaway lib, brings characters into the game over
telnet, and checks what they see. The server is the harness build, `ageland_harness`, except
for the login and boot scenarios, which run the shipped `ageland` (see Writing a scenario). The lib is built from the small test world in
`tests/integration/world` plus an account and characters that `bin/rotstool` writes from the
characters the scenario declares. Of a developer's `lib/`, only two parts are copied in:
`lib/text` exactly as it stands in the working tree, and those `lib/misc` files that git
tracks. Only `lib/misc` is limited to tracked files.

Both launchers direct account mail to `account-mail.txt` in that server's run
directory. Each delivery replaces the previous message. After the prompt,
`accounts.take_mailed_code(run_dir, email)` consumes the verification code.
Pass `reset=True` for password resets. The server never uses the host's mail
configuration.

A scenario fails when the server shows trouble, even if its own checks pass:

- a crash marker in the server log (a sanitizer report or the `Error: signal` line the
  server prints when it catches a fatal signal);
- a `SYSERR` line the harness does not expect: one containing none of the fragments the test
  names with `@pytest.mark.expect_syserr(...)` (below, "Writing a scenario");
- a fragment the test names with `@pytest.mark.expect_syserr(...)` that no `SYSERR` line
  contains by the time the server has stopped;
- the server exiting during the test, or, when it is stopped, exiting with a non-zero status or
  without logging its shutdown notice.

`rots_harness/` holds the pieces (telnet, characters, launchers, the lib builder, crash
checks, sessions); `conftest.py` turns them into pytest fixtures; `scenarios/` holds the
scenarios; `unit/` tests the harness itself without a server.

## Setup

1. Build the server, the harness build of the server (`ageland_harness`) and `rotstool`:

   ```bash
   make configure && cmake --build build --target ageland ageland_harness rotstool
   ```

   The binaries are 32-bit Linux programs. On a Mac, build them inside the Docker container
   (Ubuntu 22.04, which builds them with `-m32`):

   ```bash
   docker compose run --rm -T rots bash -lc 'make configure && cmake --build build --target ageland ageland_harness rotstool'
   ```

   That build is itself a Docker job writing this checkout's `build/` tree, so lock
   `build:<checkout>/build` for it by hand first (see Shared Docker lock below) and remove the
   lock when the build ends. A run whose server binary, `ageland_harness` (for a test not
   marked `real_login`) or `rotstool` is missing stops at once with the build command for its launcher.

   `make integration-build` runs that build (`make configure`, then the three targets with
   `--parallel $(JOBS)`), on Linux or inside the container
   (`docker compose run --rm -T rots bash -lc 'make integration-build'`). A program older than
   the newest `.cpp` or `.h` file it is built from also stops the run with the build command.
   That is any such file under `src/` except `src/tests/`, with `src/harness/` counting only for
   `ageland_harness`, `src/tools/rotstool/` only for `rotstool` and `src/main.cpp` only for
   `ageland`. `ROTS_IT_ALLOW_STALE=1` runs it anyway. The check compares modification times
   only, so a deleted source goes unnoticed and files copied with their old times can read as
   fresh; `ROTS_IT_ALLOW_STALE=1` is also the way past a wrong verdict.

2. Create the virtual environment once, from the repository root (Python 3.9 or later):

   ```bash
   python3 -m venv .venv && .venv/bin/pip install -r tests/integration/requirements.txt
   ```

## Running

```bash
make integration-unit PYTHON=.venv/bin/python           # the harness's own tests; no server
make integration PYTHON=.venv/bin/python                # every scenario
make integration PYTHON=.venv/bin/python GROUP=boot     # one group
make integration PYTHON=.venv/bin/python GROUP=shaping_zone_editor  # one subgroup of a large group
make integration PYTHON=.venv/bin/python JOBS=8         # every scenario, on 8 parallel workers
make integration-plan PYTHON=.venv/bin/python           # only show what make integration would run
```

A group is a marker such as `boot`, registered by its file `tests/integration/groups/<group>.txt`,
which holds the group's one-line description. `GROUP` may be an expression such as
`GROUP="boot or other"`; it always stays inside the `scenario` filter. A name that no group file,
`pytest.ini` or pytest itself registers stops the run with a usage error that lists the registered
names, so a misspelt group never passes by selecting nothing.

A large group is split into subgroups, one behaviour each. A file
`tests/integration/groups/<group>/<sub>.txt`, beside `<group>.txt`, registers the subgroup
`<group>_<sub>` with its one-line description; a subgroup has no subgroups of its own. Every test
of a group with subgroups marks the group and exactly one of its subgroups, and a test marking a
subgroup also marks its group. Under `make integration` collection stops with a usage error naming
each test that breaks either rule; pytest with `-n` (so `CI=true` with `JOBS` above 1) ends with
`Interrupted:` and the same list, exit status 2. `make integration-unit` checks the rules too. So
`GROUP=shaping` still runs every shaping test, and `GROUP=shaping_zone_editor` runs the zone
editor's alone.

`JOBS=<n>` runs the selected scenarios on `n` pytest-xdist worker processes, each scenario still
on its own fresh server. A scenario spends most of its time waiting on an idle server, so the
run's time falls almost in proportion to `n`. `JOBS` unset or `1` runs them one at a time in
one process. Only a `JOBS` given on the command line or in the environment counts: the default
`make build` uses (the number of cores) never makes `make integration` parallel.
Every run writes each test's result and time to `build/integration/results.xml` (JUnit XML) and
lists the 25 slowest tests at the end.

The workers of one run share:

- the Docker lock, which the controlling pytest process takes once for the whole run (see Shared
  Docker lock below); the workers never take it;
- the run's template folder, `build/integration/libs/<session id>/`: a worker that needs a
  character set's template no worker has finished builds it, and once one is complete every
  worker uses it.

Every run has its own template folder and run directories, so two runs in one checkout do not
disturb each other's tests. With the `docker` launcher the second run waits for the first's lock;
with the `local` launcher both run at once. Both runs write `build/integration/results.xml`, so
it holds the results of whichever finished last.

### The run plan

`make integration` (`rots_harness/run_plan.py`) first prints its plan: one numbered checkbox per
selected group with its test count and estimated minutes, then the total, the launcher, `JOBS`
and any `ROTS_IT_SHARD`. A group with subgroups is a numbered header with its totals, followed by
its selected subgroups, indented, each a numbered checkbox. A test counts toward every group that
marks it; the total counts it once. Each group counts only the tests that will run, so a test
another left-out group also marks is not counted. With `ROTS_IT_SHARD` the plan shows this
shard's share of the tests left after the groups left out, which is what the run then runs.
`make integration-plan` prints the plan and exits 0 without asking or running anything.

- At a terminal every group starts ticked. Numbers (and ranges such as `3-5`) toggle groups, `a`
  ticks all, `n` unticks all, Enter or `y` starts and `q` (or Ctrl-C) cancels. A header's number
  unticks all its subgroups when any is ticked and ticks them all otherwise; its box shows `x`
  for all ticked, `-` for some and blank for none. A range toggles each subgroup it covers once,
  a header covering its subgroups. With no answer
  for 5 minutes the run starts with the groups still ticked; the first answer stops that
  countdown. Unticking a group drops every test it marks, even one another ticked group marks.
  A run that started by itself gets no input from the terminal.
- Without a terminal (scripts, agents, `docker compose run -T`), a run estimated under
  `ROTS_IT_CONFIRM_MINUTES` (default 10) starts at once. A longer one, unless `CONFIRM=yes` is
  given, prints the plan and one line starting `ROTS_IT_NEEDS_CONFIRMATION:`, and stops with exit
  status 10, so whoever runs it can ask first or choose fewer groups. Through `make` the status is
  2 (below), so a script looks for that line instead.
- `CONFIRM=yes` starts the run as soon as the plan prints, without asking.
- `SKIP_GROUPS="poison summon"` (spaces or commas) leaves groups out; they are listed as skipped.
  A group leaves out all its subgroups, and a subgroup only itself. A name no group file
  registers stops the run with the registered names.
- A run that left groups out ends with a `Repeat: make integration ... CONFIRM=yes` line that
  repeats the choice. It names each unticked subgroup, or the group when all its subgroups were
  unticked.
- With `CI=true` (GitHub Actions sets it) none of this happens: the run is the plain pytest
  command, with no plan. A `SKIP_GROUPS` given there still leaves its groups out, and an
  unregistered name in it still stops the run.

| Exit status | Meaning |
| --- | --- |
| 2 | a `SKIP_GROUPS`, `CONFIRM`, `ROTS_IT_CONFIRM_MINUTES` or `ROTS_IT_SHARD` value it cannot use (pytest also uses 2 for an interrupted run) |
| 10 | no terminal, and the estimate reached `ROTS_IT_CONFIRM_MINUTES` without `CONFIRM=yes`; the `ROTS_IT_NEEDS_CONFIRMATION:` line says so |
| 11 | cancelled at the prompt or while collecting the tests; nothing ran |
| anything else | pytest's own status |

These are the statuses of `rots_harness/run_plan.py`. `make` itself exits 2 whenever its command
fails, and only names the command's status in its message (`Error 10`), so through `make` a
needed confirmation shows only in the `ROTS_IT_NEEDS_CONFIRMATION:` line.

Estimates come from `build/integration/durations.json`. A run records the time (setup, call and
teardown) of each scenario that ran to the end: one that passed or failed as an expected
failure replaces its recorded time, and one that failed only raises it (or, with no time yet,
gets one only above 15 seconds). A scenario that errored
in setup or teardown, or was skipped, keeps its earlier time, and an interrupted run records
nothing. A scenario with no recorded time counts 15 seconds. The minutes are divided between
the `JOBS` workers, never more workers than tests, so they are only approximate; the plan says
how many tests had no recorded time.

### The groups your changes reach

```bash
make integration-changed PYTHON=.venv/bin/python                    # changes since origin/release-frodo
make integration-changed PYTHON=.venv/bin/python BASE=origin/master
```

`make integration-changed` (`rots_harness/changed_groups.py`) lists the files changed since the
merge base with `BASE` (default `origin/release-frodo`; only a `BASE` on the make command
line counts, not an exported one), uncommitted changes to tracked files and untracked files git
does not ignore. A renamed file counts as both its old and its new path. It chooses groups by
the pull request rules under Continuous integration below, without a description, prints why
(with the commit `BASE` resolved to, so an out-of-date `origin/...` shows), and runs
`make integration` with the result, which shows its plan as any run does. An inherited `GROUP`
never narrows it; `SKIP_GROUPS` and `CONFIRM` on its command line reach that run. One rule is
local only: a changed game header (`src/**/*.h` outside `src/harness/` and `src/tests/`) also
runs every group, since constants and layouts in headers reach any scenario. CI leaves it out
because most pull requests touch a header. Changed game code (`.cpp`) is listed but selects no
group, except the code that loads, saves or converts players (below): name its groups with
`GROUP=` or run every scenario. To see the choice without running it:

```bash
PYTHONPATH=tests/integration .venv/bin/python -m rots_harness.changed_groups --list-only
```

## Continuous integration

The `Integration` workflow (`.github/workflows/integration.yml`) runs on pull requests into
`master`, `release-frodo`, `release-frodo-next`, `release-frodo-architecture` and
`release-frodo-server-integration`.
The same PR targets support requested ASan checks. Integration runs every scenario on each push to
`release-frodo` or `release-frodo-next`. Its "Choose the integration groups" job first runs
`make integration-unit`, which includes the test world check (`unit/test_world_files.py`), so a
broken world fails in seconds. A pull request runs:

- `boot`, always;
- each group or subgroup its description names as `@integration-test-<group>`, such as
  `@integration-test-poison` or `@integration-test-shaping_zone_editor`, or every group for
  `@integration-test-all`;
- the groups of each scenario file it changes, and the group of each group file it changes; for
  a group whose subgroups the file also marks, only those subgroups, not the whole group;
- the groups of each scenario file that imports a changed scenario file (one level);
- `account_menu_store` and `character_round_trip` when it changes a `.cpp` or `.h` file that loads,
  saves or converts players: the components and server files that `PLAYER_STORAGE_COMPONENTS` and
  `PLAYER_STORAGE_FILE_PREFIXES` list in `rots_harness/ci_groups.py`;
- `bank` when it changes `src/mob_progs/banker.cpp` or its header, which load and save the vaults;
- every group when it changes the harness: `rots_harness/`, `conftest.py`, `pytest.ini`,
  `requirements.txt`, the test world (other than its notes), a scenario file other than a
  `test_*.py`, `src/harness/`, `src/tools/rotstool/`, the `Dockerfile`, the image action
  (`.github/actions/dev-image/`) or `integration.yml` itself, though not the ASan workflow
  (below);
- every group for shared build changes under `src/cmake/` or `src/components/`, a
  `component.mk` under `src/`, `src/CMakeLists.txt`, or the `CMakeLists.txt` of any
  component listed in the checkout's `src/components/standalone.txt`
- every group for a `lib/` file the harness copies into every test's lib (`lib/text/` and the tracked
  `lib/misc` files in `rots_harness/libbuilder.py`).

A renamed file counts as both its old and its new path, so moving a file out of one of these
folders still counts. In CI, a change to the game's other code adds no group by itself, headers
included (locally a header runs every group, as above), so name the groups whose behaviour it
touches. That includes `db.cpp`, which loads old player files among much else. A name no group file registers fails the job and lists the registered groups.
Tokens inside an HTML comment (`<!-- -->`) are ignored. Editing the description reruns the jobs,
and the "Choose the integration groups" job's summary lists the groups that run and why. A run of
every group is split across `INTEGRATION_SHARDS` parallel jobs, `shard 1/N` to `shard N/N`, through
`ROTS_IT_SHARD`; a run of chosen groups is one job. Every job runs its scenarios on
`INTEGRATION_JOBS_PER_SHARD` pytest-xdist workers (`JOBS`), the one job of a run of chosen groups
included. Both values are set once, at the top of `.github/workflows/integration.yml`. A GitHub-hosted runner has 4 CPUs, and every job takes one
runner from the account's shared limit on concurrent jobs. Each job uploads its
`build/integration/results.xml`, with every test's result and time, as its
`integration-results-shard-<k>` artifact, pass or fail. When a scenario fails, its kept run
directories are uploaded as that job's `integration-runs-shard-<k>` artifact.

A sharded run also checks its own coverage. The select job lists the selected scenarios
(`rots_harness/shard_coverage.py`), uploads the list as the `integration-selection` artifact,
and says in its summary how many of them have no time in `shard_durations.json`. After the
shards finish, pass or fail, the "Check every selected scenario ran once" job compares every
shard's `results.xml` with that list. It fails when a shard uploaded no results, or when a
selected scenario ran in no shard or in more than one, or a scenario ran that was not selected.

The shards are balanced by each test's time in `tests/integration/shard_durations.json`, so
every shard takes about as long; a test the file lacks counts 15 seconds. Each test still runs in
exactly one shard. Refresh the file when tests are added or their times change, from every
shard's results of one or more recent full runs that ran with the workflow's current
`INTEGRATION_SHARDS` and `INTEGRATION_JOBS_PER_SHARD`. Take them only from a push to
`release-frodo` or `release-frodo-next`, or from a pull request whose branch is in this repository
(not a fork), and never from an ASan run, whose artifacts share these names but whose times are
slower, since the file decides how CI splits every later run:

```bash
gh run download <run id> --pattern 'integration-results-shard-*' --dir build/ci-results/<run id>
make integration-shard-durations PYTHON=.venv/bin/python RESULTS=build/ci-results
```

Each test's time is its median over every `results.xml` under `RESULTS`, leaving out runs where it
failed, errored or was skipped (an expected failure counts); a test no result file timed is dropped
from the file. A results file that is not plain UTF-8 (one with a byte-order mark, a NUL byte or
another declared encoding), holds a DOCTYPE or entity declaration, or is larger than 16 MB stops
the refresh, and a time that is not a number of seconds is left out with a warning. A refresh that
would time fewer than 90% of the tests the file holds now, such as one missing a shard, is
refused; after removing tests on purpose, run
`PYTHONPATH=tests/integration .venv/bin/python -m rots_harness.shard_durations --force build/ci-results`.

Each job loads the development image from the Actions cache, or from the repository's
`dev-image-jammy-<hash>` pre-release for the `Dockerfile`'s hash, and builds it from the Ubuntu
snapshot only when neither has it, so a snapshot outage stops only a pull request that changes
the `Dockerfile`. `.github/workflows/dev-image.yml` publishes that pre-release on a push.

### Memory checks on request (ASan)

The `ASan` workflow (`.github/workflows/asan.yml`) builds the unit tests, the server, the
harness server and `rotstool` with AddressSanitizer and runs the tests a pull request's
description asks for, so a pull request can show it adds no memory errors. A pull request that
fixes memory errors names the tests that prove them. Without a token nothing runs. The tokens,
read outside HTML comments as above (`rots_harness/asan_selection.py`):

| Token | Runs |
| --- | --- |
| `@asan-test-all` | every unit test, and every scenario split across shards; it wins over every other token |
| `@asan-test-<group>` | one group or subgroup, named as for `@integration-test-<group>` |
| `@asan-test-unit=<filter>` | the unit tests a GoogleTest filter matches, such as `@asan-test-unit=BankGameFolder.*`; repeatable |
| `@asan-test-scenario=<id>` | one scenario file or test, relative to `tests/integration`, such as `@asan-test-scenario=scenarios/test_bank.py` or `@asan-test-scenario=scenarios/test_boot.py::test_an_implementor_logs_in_to_immortal_start`; repeatable |

Tokens combine: each unit filter, group and scenario token adds its tests. Unit tests run only
for `all` or a unit token, and scenarios only for `all`, a group or a scenario token, so a pull
request asking only for unit tests builds no server and runs no scenario. The unit filters are
joined with `:` into one `--gtest_filter`. Tokens are lower case. Each value runs to the next
whitespace, so write a token as plain text, outside backticks, with a space or line break after
it. Every value must pass a strict check:

- A filter holds only letters, digits and `_ . * ? :`, with `:` between patterns. A `-` is
  refused: GoogleTest reads the first one as the start of the tests to leave out, so beside
  another unit token it would leave out that token's tests too. Name the tests to run instead.
- A scenario id is `scenarios/test_<name>.py`, optionally followed by `::<test name>` and a
  parameter id in brackets made of letters, digits and `_ - . / % ~`, such as
  `[exactly-100]`. The file must exist. A parameter id with a space cannot be named; name the
  test to run every case.
- `all`, `unit` and `scenario` are never group names. A group no group file registers fails the
  job and lists the registered ones.

A token that fails its check stops the "Choose the ASan tests" job, naming the token and the
reason; characters outside a plain ASCII set are shown as `?`. A token that selects no test fails
the run too, beside `@asan-test-all` as well: each group and scenario token is collected in that
job before anything is built, and each unit filter is listed against the unit tests binary
before the unit tests run, since GoogleTest passes a run of no tests. The job reads the
description from the event file, not from the environment, so a description of any length works.

Every push and every edit of the pull request (its description, title or base branch) starts a
new run while the description has tokens, and each new run cancels the pull request's run in
progress, whatever either one tests. An edit that removes every token cancels the run in progress
and starts nothing. Re-running a job of an older run puts that run back in the group: it cancels
a newer run in progress, or a newer run started later cancels it.

`@asan-test-all` therefore runs again on every push, about 9 runners each time. Remove it from the
description once its run is done; naming the tests that prove a change is the normal use. Two
pull requests running `@asan-test-all` at once take 18 runners, and other workflows' jobs queue
behind them.

The jobs:

- "Choose the ASan tests" reads the tokens and lists what runs and why in its summary.
- "ASan unit tests" builds `ageland_tests` and runs it once, with the joined filter or every
  test, each test named in the log as it runs (two lines a test, about 1,700 tests). 40
  minutes.
- "ASan scenarios" builds `ageland`, `ageland_harness` and `rotstool` and runs the scenarios on
  `ASAN_JOBS_PER_SHARD` (4) pytest-xdist workers, one per runner CPU. A run of chosen scenarios
  is one job; `@asan-test-all` splits every scenario across `ASAN_SHARDS` (8) jobs as a full
  `Integration` run does, and a coverage job checks each ran once. 40 minutes per job. Its
  summary says whether the scenarios passed and, when they failed, names the artifact holding
  the kept run directories and quotes each `ERROR: AddressSanitizer` line from their logs.

ASan runs code 2 to 3 times slower, so these run half the workers of an `Integration` job on twice
the shards, and `ROTS_IT_HOUR_TIMEOUT` is 30. Eight shards and the unit job take 9 runners, leaving
room for `CI` and a full `Integration` run under the organisation's limit of 20 concurrent jobs.
The workflow's concurrency group, `asan-<pull request>`, is its own, so it never cancels an
`Integration` or `CI` run.

Every program runs with `ASAN_OPTIONS=detect_leaks=0:detect_container_overflow=0:exitcode=23`, and
the build step fails when a program lacks the sanitizer's runtime or instrumented code. A
sanitizer report fails the run:

- In the unit tests, the first report ends the binary with status 23. A GoogleTest death test
  waiting for status 1 therefore fails on a report instead of passing.
- In a scenario, the server's output is its `game.log`. The harness fails the test on the
  report's `AddressSanitizer` line or the server exiting with any non-zero status (the list
  under "What it is"). A report from `rotstool` fails the test's lib build. Each failed
  scenario's run directory, with its `game.log`, is uploaded as `asan-runs-shard-<k>` and kept
  for 14 days.

The build is `make configure BUILD_DIR=build-asan` with the workflow's `CMAKE_CONFIGURE_ARGS`
(`-DCMAKE_BUILD_TYPE=Debug` and `-fsanitize=address -fno-omit-frame-pointer -g`). It writes the
programs to `bin/`, where the harness runs all three from, so reproduce it in a fresh clone or a
copy of the checkout rather than over a working `bin/`.

## Launchers

The harness runs the i386 programs in one of two ways:

- `local` runs them directly. It is the default on Linux, which needs the i386 runtime for it
  (for example `libc6:i386`); without it, set `ROTS_IT_LAUNCHER=docker`. Each pytest-xdist
  worker gives its servers ports from its own band of 400 (worker `gwN` from 20000 + 400 N, below
  the system's ephemeral ports), so two workers never share a port; a run without workers lets
  the system choose. A server counts as ready only once its own `game.log` says
  `Entering game loop.`, so a login prompt from another process on the same port is never
  mistaken for it.
- `docker` runs each server and each `rotstool` call through `docker compose run` with this
  checkout's `rots` service. It is the default everywhere else. Every container is named
  `rots-it-...` and publishes the server on a random loopback port, so the service's fixed
  `rots` container name and host port 1024 are never used. Everything a container touches
  lives under the checkout, which the service mounts at `/rots`.

Sanitizer variables (`ASAN_OPTIONS`, `LSAN_OPTIONS`, `UBSAN_OPTIONS`, `ASAN_SYMBOLIZER_PATH`)
are forwarded to the server by the `local` launcher only.

Environment variables:

| Variable | Default | Meaning |
| --- | --- | --- |
| `ROTS_IT_LAUNCHER` | `local` on Linux, `docker` elsewhere | `local` or `docker`; empty means the default |
| `ROTS_IT_BINARY` | `bin/ageland` | the server binary for tests marked `real_login` (every other test runs `bin/ageland_harness`), relative to the repository root |
| `ROTS_IT_SEED` | `20261011` | the random seed for `rotstool` and every server |
| `ROTS_IT_KEEP` | unset | `1` keeps every run directory and template |
| `ROTS_IT_LOCK_WAIT` | `600` | seconds to wait for the Docker lock, a finite number |
| `ROTS_IT_DOCKER_LOCK_DIR` | `/tmp/rots-docker-lock` | the shared Docker lock directory |
| `ROTS_IT_HOUR_TIMEOUT` | `10.0` | seconds `server.advance_hours` allows per game hour, a positive finite number |
| `ROTS_IT_SHARD` | unset | `k/N`, such as `2/4`: runs only the k-th of N shares of the selected tests, balanced by `shard_durations.json` (see Continuous integration); a shard left with no tests passes, with or without `JOBS` workers |
| `ROTS_IT_ALLOW_STALE` | unset | `1` runs a program older than its sources, for example to test an old build on purpose |
| `ROTS_IT_CONFIRM_MINUTES` | `10` | the estimate, in minutes, from which `make integration` without a terminal needs `CONFIRM=yes`; a positive number (see The run plan) |

A `ROTS_IT_LAUNCHER`, `ROTS_IT_SEED`, `ROTS_IT_LOCK_WAIT`, `ROTS_IT_BINARY`,
`ROTS_IT_HOUR_TIMEOUT` or `ROTS_IT_SHARD` value the harness cannot use stops the run before any test with a usage
error naming the variable and its value.

## Shared Docker lock

Docker jobs on one host share the lock directory `/tmp/rots-docker-lock` and run at the same
time. Each job locks only the resources it uses, so a harness run in one checkout runs while
another checkout builds, runs a game or runs its own scenarios.

| Resource | Lock it when the job | Conflict it prevents |
| --- | --- | --- |
| `build:<checkout>/<tree>`, e.g. `build:slot-3/build` | builds into that tree, or runs programs from it | a build replacing programs another job is running, or two builds corrupting one tree |
| `port:<n>`, e.g. `port:1024` | publishes that host port (`--service-ports`, `-p 1024:1024`, `docker compose up`) | two containers publishing one port; `up` also claims the service's fixed `rots` container name |
| `game:<checkout>` | runs a game on the checkout's own `lib/` | two games writing the same accounts, player files and logs |
| `timing` (optional) | is timing-sensitive | other jobs' builds starving it; builds wait for it or use `-j2` |

`<checkout>` is the checkout's folder name. A job starts only when no other lock file names a
resource it needs. Its lock file has a session-unique name, such as
`<session>-<purpose>.lock`, holds these lines and is deleted when the job ends, however it ends:

```text
session: <who is running it>
repo: <checkout path>
resources: <space-separated resources, e.g. build:slot-3/build>
image: <image>
purpose: <what it is for>
started: <ISO time>
expected: <expected duration>
```

A lock file with no `resources:` line follows the old one-job-at-a-time convention: it holds
its checkout's build trees and `port:1024`. One older than three hours is probably stale; ask
whoever wrote it before removing it. If the directory does not exist, create it
(`mkdir -p /tmp/rots-docker-lock`).

With the `docker` launcher the harness takes its own lock, `harness-it-<pid>-<id>.lock` on
`build:<checkout>/build`, before the first test runs, holds it until every worker and server has
stopped, and then removes it. The controlling pytest process takes it, once per run however
many workers `JOBS` starts. A run that selects no scenario, `--collect-only`, and a run whose
server or `rotstool` is missing take no lock (each scenario then fails at once with the build
command); a run on workers takes it whatever it selects, because its controlling process
does not see the selection. It waits only while another lock file holds that tree: a build
into it, another harness run in the same checkout, an old-style lock for the same checkout, or a
lock file it cannot read. It waits up to 10 minutes (`ROTS_IT_LOCK_WAIT`), printing which lock
files hold the tree, then stops the run before any test.

Ctrl-C, SIGTERM and SIGHUP all end the run the same way: the harness stops the server it
started and removes its lock file. Under `make integration`, a SIGTERM or SIGHUP sent to `make`
reaches pytest through the run plan, which passes on the first one. A `harness-it-<pid>-<id>.lock` whose process is no longer
running (a run that was killed outright) is removed automatically, and the removal is printed.
The harness never removes any other lock file.

Do not hold a lock on this checkout's `build/` tree around `make integration`: the harness would
wait for it and then fail. The `local` launcher takes no lock.

## Run directories

Each test gets `build/integration/runs/<id>/` holding:

- `test-id.txt`, the test's node id;
- `lib/`, the test's own copy of the lib;
- `game.log`, the server's output (its standard error only, on `ageland_harness`);
- `stdout.log`, on `ageland_harness` only: the server's ordinary standard output, without the
  `harness: ` lines (the ready line and the replies to time requests);
- one transcript per character (`testimm.txt` for `Testimm`), the text the character read;
- `testimm.telnet.log`, one line per telnet event in both directions, text included;
- `testimm.received.bin` and `testimm.sent.bin`, the raw bytes each way;
- after `server.restart()`, `game.boot-<n>.log` (and `stdout.boot-<n>.log`), the logs of the
  server before the restart, numbered from 1.

The fixture password goes out as plain bytes, so it appears in the `.telnet.log` (as text) and
in the `.sent.bin`. It is a fixture password, not a real credential, but run directories are
local test artefacts: do not paste them into issues or pull requests.

A passing test's directory is deleted. It is kept when the lib or server fails to set up after
the lib was copied in, when any test in the session has failed, when the server's checks fail,
when the run is interrupted (Ctrl-C, SIGTERM or SIGHUP), or with `ROTS_IT_KEEP=1`. With `JOBS`,
"any test in the session" means any earlier test on the same worker: the failing test's
directory and every later one on that worker are kept, while the other workers keep only their
own. Kept directories are listed, each with its test, in a "kept run directories" section at the
end of the run, once, whichever worker kept them. An interrupt from a terminal also reaches the
server and ends it, so during an interrupted run the server checks do not fail the test: what
they found is listed under the kept directory instead. Template libs, one per character set,
are built once per run under `build/integration/libs/<session id>/` and deleted at the end
unless `ROTS_IT_KEEP=1`.
Containers use `build/integration/tmp` as their `TMPDIR`.

## Writing a scenario

Mark the test `scenario` plus its group, declare its characters with
`@pytest.mark.characters(...)` using the definitions in `rots_harness.characters`, and log in
through the `server` fixture:

```python
import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, custom_mage

pytestmark = [pytest.mark.scenario, pytest.mark.boot]

MAGE = custom_mage(level=30, load_room=world.ROOM_ARENA_CENTRE)


@pytest.mark.characters(IMPLEMENTOR, MAGE)
def test_the_mage_starts_in_the_arena(server) -> None:
    implementor = server.login(IMPLEMENTOR.name)
    mage = server.login(MAGE.name)
    looked = mage.command("look")
    assert looked.room_name() == world.ROOM_ARENA_CENTRE_NAME, looked.text
```

All of a test's characters belong to one harness account, listed in marker order.
`server.login(name)` brings the named character into the game, so the order does not matter to
logging in. On `ageland_harness` it sends one line at the email prompt,
`harness-enter <token> <account email> <character name>`, with the token from the server's
ready line; the server enters the character as the login dialogue does and shows the same
arrival text. A refused entry fails the test with the server's reason (`Harness entry refused:
...`). A refusal by the game's own rules, such as a blocked account or wizlock, is logged without
`SYSERR`, so a test can expect it with `pytest.raises(LoginRefused)`; a malformed line or a wrong
token is logged as a `SYSERR`. On plain `ageland` it walks the account menu and picks the character by name. It returns
a session whose `command(text)` returns the command's output; the fixture quits every session
after the test. The game lets an account have only one character
online unless the account owns a character above level 91, so a test that logs in two
characters at once also declares one above that level, such as `IMPLEMENTOR` (level 100).

A session answers the server's telnet negotiation as a client profile from
`rots_harness.telnet_profile` directs. The default, `SILENT_CLIENT`, never answers;
`REFUSING_CLIENT` refuses every option, `MSDP_CLIENT` accepts TTYPE, ECHO, NAWS, CHARSET and
MSDP, and `FULL_CLIENT` accepts every option RotS knows. Pass one as
`server.login(name, client=MSDP_CLIENT)`, or open the session with
`server.connect(name, client=...)` to check negotiation before calling its `login()`;
`server.relog(session)` logs in again as the same client. Replies go out when the test next
reads. `expect_negotiation` and `expect_subnegotiation` wait for telnet events,
`send_negotiation`, `send_subnegotiation` and `send_msdp` send them, and `telnet_events` lists
every event both ways. `scenarios/test_telnet_clients.py` (group `telnet`) is the worked example.

`command` stops at the first text ending in `>` or `]`, which `stat`, `where` and the editors
print mid-reply. Shared modules in `rots_harness/` hold the helpers and fixed texts scenarios use
instead of writing their own, among them:

- `replies.reply_to(session, line, outcomes)` for a reply read up to one of its outcomes;
- `stat_reading.read_stat(implementor, "player testsaint")` and the stat-line patterns;
- `immortal_commands.goto`, `load_object`, `give_new_object` and `wizset`, each checking its
  reply as far as its keyword arguments ask;
- `game_log.wait_for_log_count(server.handle.log_path, line, count)`;
- `game_text` for the game's fixed messages and `world` for shared rooms, objects, mobs and
  their names, such as `world.ROOM_ARENA_CENTRE_NAME`.

The skill's lookup table,
[`.agents/skills/rots-integration-scenario/shared-helpers.md`](../../.agents/skills/rots-integration-scenario/shared-helpers.md),
lists every shared helper and constant by what it is for, and the keyword arguments that choose
how much each checks. `unit/test_scenario_shared_helpers.py` fails when a scenario file defines a
function named like a shared helper, or a text or vnum equal to a shared constant.

- **A second file moves it.** A helper or constant one scenario file uses stays in that file.
  When a second scenario file needs it, it moves to the shared module whose docstring covers it
  (shared-helpers.md, "Where a new shared name goes"), with a unit test, and both files import
  it.
- **A shared addition runs every group.** CI treats any edit under `rots_harness/` as a harness
  change and runs every group, where an edit to one scenario file runs only its own groups, so
  batch shared additions into one change.
- **Known-bugs files import from their base file.** `test_<base>_known_bugs.py` imports what it
  shares with `test_<base>.py` from that file, and imports `rots_harness` names from
  `rots_harness`, never through the base file. A scenario file another one imports imports no
  scenario file: CI follows importers one level only (`unit/test_ci_groups.py` checks it).
- **Names follow one rule.** `*_FORMAT` for a format string, `*_REPLY` for a line answering the
  reader's own command, `*_START`, `*_END` and `*_PART` for a fragment, `*_SECONDS` for a wait,
  `*_SHORT_DESCRIPTION` and `ROOM_<X>_NAME` for names; any other fixed line is named for what it
  is.

A character can also start with stored values that `wizset` would otherwise set after login:
`Character(..., stored=StoredValues(gold=500, lea=40, specialization="fire"))`, each named and
limited like its `wizset` field. Mobs and floor objects the test needs from the start go in the
test's world with `@pytest.mark.world_resets(MobReset(mob_vnum, room_vnum),
ObjectReset(object_vnum, room_vnum))` (`rots_harness/world_resets.py`): boot places them before
the first login. A server on the wall clock resets a zone again when its lifespan ends, which
brings back a placed mob a test has purged or killed; a test that relies on a mob being gone
loads it with `load mob` instead. The skill's harness reference lists the fields and their
limits.

A new group needs its own file, `groups/<group>.txt`, holding one line that says what the group
pins; `conftest.py` registers a marker for each file. A test in a group with subgroups (a folder
`groups/<group>/`) also marks one of them: add it to `pytestmark` when the whole file belongs to
one, or as `@pytest.mark.<group>_<sub>` on each test otherwise.

The test world's fixtures are listed by `make world-catalogue PYTHON=.venv/bin/python`
(`ZONE=<n>` for one zone, `CATEGORY=rooms` for one table), and explained in one notes file per
zone, `world/notes/zone-<n>.md`. A new scenario area adds its own zone (its world files, vnums,
map square and notes file), its own group file, and keeps its room constants in its scenario
file; `rots_harness/world.py` holds only the rooms, objects and mobs, and their names and short
descriptions, that two or more scenario files name (`ROOM_*`, `OBJECT_*`, `MOB_*`,
`ROOM_*_NAME`, `*_SHORT_DESCRIPTION`). `make
integration-unit` checks the world's files (`unit/test_world_files.py`): index order, ascending
vnums, zone ranges and map squares, notes files and leftover conflict markers.

Which server a test gets depends on its markers:

- No schedule marker: `bin/ageland_harness --schedule real-time`, whose world advances with
  the wall clock exactly as the live server's does, and whose characters enter with the token.
- `@pytest.mark.schedule("affect-hours")`: `bin/ageland_harness` with that schedule, whose game
  time stands still until `server.advance_hours(n)` runs `n` whole game hours of the hourly and
  fast updates and returns once the server acknowledges them. Zone resets, mob activity, combat
  and skill timers do not run under that schedule. Its characters also enter with the token.
- `@pytest.mark.real_login`: the shipped `bin/ageland` (`ROTS_IT_BINARY`), whose characters log
  in through the account menu. Use it only for a test of the login dialogue, the account menu
  or the boot itself, or one that opens its own connections at the email prompt; the account
  and boot scenario files carry it in their `pytestmark`. It cannot be combined with a
  schedule.

`advance_hours` fails a test without a schedule marker.

Any `SYSERR` line fails a test unless the test expects it. A test that pins a `SYSERR` the game
logs names it with `@pytest.mark.expect_syserr("fragment", ...)`, one or more literal fragments
of the line (case and spacing as logged). A `SYSERR` line containing any of them does not fail
the test, and each fragment must be contained in at least one `SYSERR` line of a server the test
booted, before or after a `server.restart()`, or the test fails after the server stops with
`expected SYSERR never logged: '<fragment>'`. Lines without `SYSERR` never count, and every other
`SYSERR` line still fails the test. Markers on the module, a class and the test add up; a
fragment named twice, an empty one or a marker with none is refused. To check how many times a
line is logged, read `server.handle.log_path` with `rots_harness/game_log.py` in the test.

`server.restart()` stops the server the way a service stop does, with SIGTERM while the
characters are still logged in, and boots a new server on the same lib, so a test can read back
what the stop saved. The new server is the same binary with the same schedule. The sessions are
closed rather than quit, since quitting saves the character itself; log in again with
`server.login(name)`, which on `ageland_harness` enters with the new server's entry token. The
stop is checked like the one after
the test, and a problem fails the test there. `server.stop()` is the stop alone, for a test that
works on the stopped server's lib; `server.restart()` then boots the next server, or the test ends.

A test may also have a character type `shutdown` or `shutdown reboot`, sent with `send_line`
because no prompt follows. It then calls `server.wait_for_own_shutdown()`, with `reboot=True` for
the second command, which waits up to 30 seconds for the server to end by itself and leaves it as
`server.stop()` does. The test fails there unless the server logged that command's last line
(`Normal termination of game.` or `Rebooting.`) and exited with its status (0 or 52), with no
crash marker or unexpected `SYSERR`. Without that call, a server that ends by itself fails the
test.

Before writing or changing a scenario, or the harness itself, read the
`rots-integration-scenario` skill (`.agents/skills/rots-integration-scenario/SKILL.md`).
