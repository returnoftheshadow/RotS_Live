# Deploy Script — Design

Date: 2026-09-13
Status: **Implemented on feat/deploy-script; manual verification on zzz-forge-test pending.**
Branch: `feat/deploy-script` (worktree `~/u/games/RotS_Live_deploy-script`), based on
`release-frodo` (a482ac7).

## What this changes

Deploying to a RotS port today is a hand-run sequence of `git pull`, `ssh`, `sftp`, and `make`
commands. This adds `scripts/deploy.py`, which runs that same sequence in order, stops at the first
failure, and tags the deployed commit. It also uploads the help files from `lib/text`, which
deploys sometimes need to carry and which today are copied by hand if at all.

## Scope

**In:** `deploy <env>` for the four ports plus test targets, `--dry-run`, source upload and build,
and help-file upload.

**Out, and why:**

- *Restarting a port, except live and test.* `deploy live --restart` runs `sudo systemctl restart
  rotslive` and `deploy test --restart` runs `sudo systemctl restart rotsbuilding` at the end
  (step 9); every other env refuses `--restart`, and without the flag nothing restarts. There is no
  separate `restart <env>` subcommand. (If coders gets it later: `systemctl restart rotscoding` per
  `docs/Running the Game.md`; 4k has no service. Help
  tables alone can also be picked up without a restart via in-game `reload xhelp`.)
- *Deploying or reverting 4k or coders.* For now only `live`, `test`, `zzz-forge-test` and
  `zzz-forge-test-4k` are approved; `deploy` and `revert` on any other env stop with a usage error
  before anything runs, dry runs included. Their table entries stay so they can be approved later.
- *Other `lib/text` files.* `motd`, `news`, `wizlist`, `immlist`, `bugs`, `typos`, `ideas`, etc. are
  owned by the server (the repo copies date from 2018–2020, and `../bin/autowiz` rewrites the
  wizlists). They are never uploaded.
- *Deleting remote files.* A help file removed from the repo is not removed from the server.
- *ssh keys.* There are none. The one password prompt per run is intentional and serves as the
  confirmation step — no separate "are you sure" prompt. `--password <password>` answers that
  prompt instead, which also skips the confirmation; it covers the ssh login only, never sudo.
- *Third-party packages.* Standard library only (Python 3.10), driving the system `ssh`/`sftp`.

## Environments

Every env is on the one server named by the required `<user>@<host>` and `<ssh-port>` arguments
(see **Usage**). Remote port dir is `/rots/<dir>`; source is `<dir>/src`,
help files are `<dir>/lib/text`.

| env                 | dir                | banner color | backup | tag prefix | source edits          | approved | `--restart`    |
|---------------------|--------------------|--------------|--------|------------|-----------------------|----------|----------------|
| `live`              | `live-default3791` | bold red     | yes    | `live-`    | —                     | yes      | `rotslive`     |
| `4k`                | `live-pkarena4000` | bold magenta | yes    | `4k-`      | `USE_BIG_BROTHER` 1→0 | **no**   | —              |
| `test`              | `dev-building4802` | yellow       | yes    | `test-`    | shutdown level 96→93  | yes      | `rotsbuilding` |
| `coders`            | `dev-coding4810`   | green        | **no** | `coders-`  | —                     | **no**   | —              |
| `zzz-forge-test`    | `zzz-forge-test`   | cyan         | yes    | none       | —                     | yes      | —              |
| `zzz-forge-test-4k` | `zzz-forge-test`   | cyan         | yes    | none       | `USE_BIG_BROTHER` 1→0 | yes      | —              |

Coders keeps no backups (`docs/Running the Game.md`). `zzz-forge-test-4k` exists so the 4k source
edit can be exercised without touching the 4k port.

This table is a single dictionary at the top of the script. Colors are ANSI and are disabled when
stdout is not a terminal.

## Help files

**Uploaded on every deploy:** every git-tracked file in `lib/text` whose name ends in `_tbl`, plus
`lib/text/help` (the plain `HELP` page). Today that is `help`, `help_tbl`, `spel_tbl`, `pray_tbl`,
`skil_tbl`, `spec_tbl`, `wizh_tbl`, `shap_tbl`, `scr_tbl`, `msdp_tbl`, `mudl_tbl`, `mdl_tbl`. The set
is computed from `git ls-files` at run time, so tables added by the help overhaul are included
without changing the script. Uploading all of them every time means every env matches the repo from
its first scripted deploy on, with no need to know what the server had before.

**Format check, before connecting:** applies to the help chapters the game indexes — the
`"text/<name>"` entries of `help_content[]` in `src/consts.cpp`, parsed at run time. The game's
parser (`build_help_index`, `modify.cpp:723`) and `do_help` (`act_info.cpp:2094`) treat **any** line
starting with `#` as the end of an entry, and the index loop never terminates without `#~`. Each
chapter file must:

- exist and be tracked;
- end with a `#~` line;
- have no line starting with `#` other than `#`, `# ` (trailing whitespace), or `#~`.

A failure names the file and line and stops the deploy. `mdl_tbl` and `mudl_tbl` are not help
chapters (whole-file reads, or unreferenced), so they are uploaded but not checked.

Known at time of writing: `lib/text/help_tbl:92` is `#RRGGBB.` (from f26d314), which truncates
`HELP COLOR` in-game and orphans the rest of that entry. This check fails on it, so it must be fixed
before the first scripted deploy.

## Usage

```
scripts/deploy.py deploy <env> <user>@<host> <ssh-port>
scripts/deploy.py deploy <env> <user>@<host> <ssh-port> --dry-run
scripts/deploy.py deploy test <user>@<host> <ssh-port> --restart
scripts/deploy.py deploy live <user>@<host> <ssh-port> --restart --world-backup
scripts/deploy.py deploy <env> <user>@<host> <ssh-port> --ref <deploy-tag|full-sha>
scripts/deploy.py revert <env> <user>@<host> <ssh-port>
scripts/deploy.py deploy|revert <env> <user>@<host> <ssh-port> --password <password>
```

`<env>` must be an approved env (see **Environments**); `--restart` is only accepted for `live` and `test`.
`--world-backup` needs `--restart` (see step 9).

`--password` (deploy and revert) answers the ssh login prompt so the run does not stop for it. The
script passes the value to the master connection through `SSH_ASKPASS` with
`SSH_ASKPASS_REQUIRE=force` (OpenSSH 8.4+): a helper script in the private temp directory prints the
`ROTS_DEPLOY_PASSWORD` environment variable, so the password is never written to disk or put on the
`ssh` command line. `-o NumberOfPasswordPrompts=1` is added so a wrong password fails at once instead
of being sent to the server three times. The dry run shows those options but never the password. It
does not answer sudo (step 3's chown still asks), and it is still visible in the deployer's shell
history and to `ps` on the local machine while the script runs.

`revert` puts an env with a backup back to its `src/backup`: it asks for the ssh password once,
restores `src/` and the help files, forces a relink, clears `src/DEPLOY_IN_PROGRESS`, and checks
that `bin/ageland` was rebuilt. It refuses coders, which keeps no backup.

`<user>@<host>` and `<ssh-port>` are required positional arguments with no defaults, so the repo
never records the login account or the server's ssh port. A missing or malformed value (a login
without exactly one `@`, a non-numeric port) stops with a usage message before anything else runs.
Deployers keep their full command in their own notes.

`--dry-run` runs the local checks (step 1's tree checks and the help format check) and prints every
remaining step with its exact command. It runs nothing on the server and nothing that changes the
local checkout (no pull, no tag fetch, tag, or push), except that with `--ref` it still adds and
removes the temporary worktree, because the plan shows that commit's files.

`--ref` (deploy only, any env) deploys a deploy tag (`<prefix>YYYY-MM-DD[-N]` for any tagged env,
such as `test-2026-10-21`) or a full 40-character lowercase commit SHA instead of the checkout. Its
use is promoting exactly what one port runs to another, e.g. live gets what test was tagged with
while `release-frodo` has moved on. Anything else (a branch, a short SHA, a revision expression) is
refused, and so is:

- a tag this script did not make: it must be annotated, under `refs/tags/` (never a branch of the
  same name), with a message starting `Deployed <sha> to <env> (` where `<sha>` is the commit the
  tag points at;
- for envs that require `release-frodo` (live), a tag or SHA whose commit is not on the
  checkout's local `release-frodo` (test may be deployed, and tagged, from a feature branch, so a
  `test-*` tag alone does not prove the commit was merged); pull first if it was merged since;
- a ref missing locally, with the `git fetch` command (against the main repo) to get it; the script
  never fetches it.

The script adds a detached `git worktree` of the commit in its private temp directory, with hooks
off, refuses it if `src/` or the help directory differ from the commit (a checkout filter, say),
and uploads `src/` and the help files from there; the checkout itself is not pulled, its
branch is not checked, and its uncommitted or untracked files do not matter. The banner's commit
line ends `(from --ref <ref>)`; the new tag goes on the ref's commit and its message ends
`from <ref>`. The worktree is removed when the run ends, dry run included. An entry a killed run left behind
(a missing `/tmp/rots-deploy-*/ref-worktree`) is removed by the next `--ref` run; no other
worktree of the checkout is ever touched. SIGTERM and SIGHUP stop a deploy or revert like Ctrl-C,
so the failure report and cleanup still run. A failed removal only warns, with the command to
finish it, and never changes the exit status.

Without `--ref`, the script deploys the checkout it lives in: `src/` and `lib/text/` next to the `scripts/` directory
holding it. In normal use that is `RotS_Live_DEPLOY`.

## Steps

Each step checks its result; any failure stops the run, skips to step 11 (close and report), and names the failed step.

**Local**

1. **Pull and check.** Stop if `git status --porcelain` shows uncommitted changes, or if `src/`
   contains untracked or ignored files whose names do not start with `.` (these would be uploaded by
   `put -r *`; dotfiles such as `src/.remember/` are not matched by `*`). Stop if the branch is not
   `release-frodo` — for `test` and `zzz-forge-test*` this is only a warning, so those ports can be
   deployed from a feature branch (with no pull; `test` is still tagged). Then `git pull --ff-only`; record the commit SHA and subject. Then compute the
   help-file set and run the format check (see **Help files**). With `--ref`, all of this is
   replaced by resolving the ref and adding its worktree (see **Usage**); only the `src/` check runs,
   on the worktree.
2. **Banner, then connect.** Print the target (`<user>@<host>:/rots/<dir>`, dir in the env's
   color), the commit, any source edits, and the help files to upload. Then open an OpenSSH master
   connection (`ssh -M -S <socket> -fN -p <ssh-port> <user>@<host>`); this is the only password prompt
   (answered by `--password` when given; see **Usage**).
   The socket lives in a fresh private (0700) temp directory. All later `ssh` and `sftp` calls pass
   `-S`/`-o ControlPath=<socket>` and do not prompt.

**Remote (ssh), commands run as `cd /rots/<dir>/src && ...`**

Before any remote command, the script asserts the port dir matches `^/rots/[a-z0-9-]+$`, and every
remote command string is built with `shlex.quote`.

3. **Pre-check.** Confirm `src`, `bin`, and `lib/text` exist under `/rots/<dir>`. Refuse the deploy
   if `src`, `bin`, `lib/text`, or any symlink under them resolves outside `/rots/<dir>` (the tool
   never touches a file outside the port's game dir; chown uses `-h`, so it never follows a link,
   and `revert` makes the same check). List paths `<user>` cannot write: everything in `src` and
   `bin`, `lib/text` itself, and each help file that already exists there. If anything is
   unwritable, run `sudo chown -h <user>` on `src`, `bin` and everything in them, on `lib/text`
   itself, and on the help files, over `ssh -t` (so a sudo password prompt reaches the terminal),
   re-run the check, and stop if anything is still unwritable. No `chmod` is ever run. Group
   membership alone is not enough when files lack group write, which is why this happens before
   anything changes — so an upload can never fail halfway on a permission error.
4. **Backup** (skipped when the env has `backup: no`).
   `rm -rf backup.new && mkdir backup.new && find . -mindepth 1 -maxdepth 1 ! -name backup ! -name backup.new -exec cp -rp {} backup.new/ \;`
   then `mkdir backup.new/lib-text` and `cp -p` each help file that already exists in
   `../lib/text` into it. Only if all of that succeeded: `rm -rf backup && mv backup.new backup`.
   Copying before `make clean` keeps the `.o` files, and `-p` keeps timestamps, so a revert only
   relinks. If any copy fails the previous `backup/` is untouched.

**Remote (sftp)**

5. **Upload.** Write a batch file to the temp directory and run
   `sftp -o ControlPath=<socket> -P <ssh-port> -b <batch> <user>@<host>`:
   ```
   lcd <checkout>/src
   cd /rots/<dir>/src
   put -r *
   lcd <temp directory>
   put build_commit.h
   lcd <checkout>/lib/text
   cd /rots/<dir>/lib/text
   put help
   put help_tbl
   ...one put per help file...
   ```
   `-b` makes sftp exit non-zero on the first failed command.

   `build_commit.h` holds the commit's short ID, which the game shows in `perf` and writes in
   `lib/perf_history`. It is written to the temp directory, not the checkout, where it would count as an
   extra file in `src/`. The backup and the revert cover it with the rest of `src/`. Source uploaded by
   hand leaves the last deploy's file in place, so the game would name the wrong commit.

**Remote (ssh)**

6. **Source edits** (4k, `zzz-forge-test-4k` and `test` only). Require exactly one line matching
   `^#define USE_BIG_BROTHER 1$` in `big_brother.h`; replace it with `#define USE_BIG_BROTHER 0` via
   `sed -i`; then require exactly one `^#define USE_BIG_BROTHER 0$` line and no `... 1` line. The
   local checkout is never edited. `test` gets one edit of the same kind: in `interpre.cpp`, the
   `shutdown` row (`COMMANDO(61, ...)`) changes `LEVEL_GRGOD - 1` to `LEVEL_GOD`, so level 93
   immortals can run `shutdown` there (level 96 everywhere else). **Danger:** `promote_port.py`
   copies a port's `src/` as it is, so promoting from the test port copies this test-only edit too.
7. **Build.** Record the server time, then `make clean`, then `make all -j2`, streaming output. Then
   require `../bin/ageland` to exist with a modification time at or after the recorded time.

**Local**

8. **Tag** (skipped for envs without a tag prefix). First fetch the env's tags from the main repo
   (`git fetch --no-tags git@github.com:returnoftheshadow/RotS_Live.git 'refs/tags/<prefix>*:refs/tags/<prefix>*'`),
   so a name another deployer already pushed is not reused. Then create an annotated tag on the
   deployed SHA named `<prefix>YYYY-MM-DD`, or `-2`, `-3`, … if that name exists, and push it
   (`git push git@github.com:returnoftheshadow/RotS_Live.git refs/tags/<name>`) so every deployer
   and dev can see what went out. The main repo is named by URL, not by remote, because remote names
   differ between checkouts. A failed fetch or push only prints a warning (a failed push also prints
   the command to push by hand): the deploy is already built, and the restart still runs. The message names the env,
   the remote dir, the SHA, and the help changes: the help files that differ between the env's
   previous tag (latest existing `<prefix>*` tag) and this commit
   (`git diff --name-only <prev> <sha> -- <help files>`), or `none`, or `first tagged deploy` when
   there is no previous tag. `git show <tag>` therefore tells whether a deploy carried help updates.
   A help file deleted from the repo since the previous tag is not listed as a help change (and, per
   **Scope**, it is not deleted on the server either).

**Remote (ssh)**

9. **Restart** (only with `--restart`, which only `live` and `test` accept). `sudo systemctl
   restart rotslive` (live) or `rotsbuilding` (test) over `ssh -t`, so a sudo password prompt reaches the terminal. It changes no file's
   owner or mode. It runs after the tag, so a failed tag leaves the port unrestarted (the report
   says so and prints the command) and a failed restart leaves the deploy tagged (the report prints
   the command and no revert hint).

   Without a sudoers rule, sudo asks for a second password here: it remembers a password per
   terminal, and each `ssh -t` is a new one. To skip that prompt, root installs a drop-in naming the
   deploying logins and nothing but this command, checked by `visudo` before it goes in place:
   ```sh
   tmp=$(mktemp) && \
   printf '%s ALL=(root) NOPASSWD: /bin/systemctl restart rotsbuilding, /usr/bin/systemctl restart rotsbuilding\n' "<user>, <user>" > "$tmp" && \
   sudo visudo -cf "$tmp" && sudo install -m 0440 -o root -g root "$tmp" /etc/sudoers.d/rots-deploy; \
   rm -f "$tmp"
   ```
   Both paths are listed because `/bin` and `/usr/bin` can name the same binary and sudo matches the
   path it resolves. The file name must not contain a `.` (sudo skips those in `/etc/sudoers.d`).
   `sudo -k; sudo -n -l systemctl restart rotsbuilding` prints the command without a prompt when
   the rule matches; `sudo -l -U <user>` shows it for another login. Every other sudo use still
   asks for a password, and step 3's `sudo chown` is not covered. Undo:
   `sudo rm /etc/sudoers.d/rots-deploy`. The script works the same either way; it only changes
   whether step 9 prompts.

   **With `--world-backup`** (added 2026-12-13), step 9 becomes *stop, world backup, start* instead
   of the restart. It replaces the by-hand backup taken for `live-2026-12-12`.
   - Step 3 also checks that `lib/accounts`, `players`, `plrobjs`, `exploits` and `world` are real
     folders (tar would store a symlink, not the data), that `backups/` and `backups/deploy/` are
     not symlinks or files, that `backups/deploy/` (if present) is the deploy user's and writable,
     and that the free space covers those folders uncompressed. The deploy user cannot read every
     folder (`lib/accounts/*` is root's, 2770), so `du` exiting 1 with a total only warns that the
     size may be low; on 2026-12-14 the data was about 255 MB on live with 19 GB free.
     `backups/` must already exist. Then it lists `backups/deploy/` and
     picks the name `rots_world_YY_MM_DD.tar.gz` (or `_2`, `_3`, … when that name or its `.partial`
     is taken). Nothing is stopped or uploaded if a check fails.
   - Step 9 is one remote script over `ssh -t`. As the deploy user it enters the port dir, then
     `backups/` (checked to be the real one), makes `deploy/` there, enters it, and checks that it is the real folder (`pwd -P`) and its own (`-O`), then sets it
     to mode 700 with no setgid bit. From then on it uses only relative names. The port dir and
     `backups/` are group-writable and not sticky, so a group member could rename
     `backups/deploy` during the build. A full path could then lead root anywhere, but the
     current folder cannot be moved. It refuses if the name or its `.partial` exists (symlinks
     included), checks the free space again, and runs `sudo -v`, the one password prompt. Ctrl-C
     or a hangup there exits 20 with nothing stopped and no file written. Only then does it make the empty
     `.partial` under `umask 077` and `set -C`. Next, `sudo sh -c` runs as root, in the same
     folder. From the password on, both shells ignore `HUP INT TERM PIPE TSTP TTIN TTOU`, so a
     lost connection (a closed pipe when ssh got no pty), Ctrl-C or Ctrl-Z cannot leave the game
     down halfway. Root then:
     1. checks again that the folder is the same real one (path given by the deploy user), owned by
        `SUDO_UID` and mode 700, and that the `.partial` is an empty plain file. If not, it exits 20
        with nothing stopped.
     2. runs `systemctl stop`.
     3. runs `tar -czf` on the five folders into `./<name>.partial`. Root refills a file the deploy
        user owns, so the result is the deploy user's and mode 600. tar's exit 1 ("file changed as
        we read it") is only a warning if the archive checks out.
     4. checks the archive with `tar -tzf` and renames it.
     5. runs `systemctl start` and, after 5 seconds, `systemctl is-active`.

     The game saves its players on the stop's SIGTERM.
   - The exit status says what state the game is in, and the report says it too:
     - 20: nothing was stopped. Sudo was refused or interrupted, the name already exists, the
       folder is not the deploy user's private one, or there is not enough space.
     - 21: the stop failed.
     - 22: **the backup failed and the game is left stopped.** Decided 2026-12-13: the deployer is at
       the keyboard and decides whether to start without a backup.
     - 23: the backup is fine, but the game did not start or did not stay up.
     - 255: ssh failed or lost the connection. The report says the server carries on if the root
       part had started (it finishes the backup and starts the game, or leaves it stopped if the
       backup fails), that nothing was stopped if not, and NOT to start the game by hand while the
       `.partial` exists: mid-tar the game looks stopped and the final name does not exist yet, so
       an early check looks like a failed backup. Then check the folder and `systemctl status`.
     - Any other status: the state is unknown.

     An interrupt prints what to check.
   - Hand-tested once on the server, 2026-12-14: with a pty (`ssh -t`, as deploy.py runs it),
     `sudo` (with `use_pty`) keeps the root part running when the ssh master is killed mid-tar. The
     master was killed right after "Backing up the world"; the report gave status 255, and the
     server still finished a complete archive (file counts equal to the live folders, no `.partial`)
     and started the game. Not hand-tested: a run without a pty (the PIPE trap is what keeps it
     alive there, covered only by the unit tests), and a sudo policy with `timestamp_timeout=0`,
     where the second `sudo` would ask again on a dead tty: nothing is stopped, but an empty
     `.partial` is left behind (safe to delete; the next run picks the next name). If a later sudo
     or OS change breaks this, run the root part through `setsid -f` or `systemd-run`.
     Also check that logind on the server does not kill a session's processes when it ends
     (`KillUserProcesses`, in `loginctl show-session` or `logind.conf`). Checked 2026-12-14: the game
     host leaves it at the default (`no`).
   - Root's `tar -C <port>/lib` still goes through folders group members can rename, so a hostile
     member could get a wrong or empty archive (never a leak: tar stores symlinks as links, and the
     file is the deploy user's, mode 600). When restoring, list the archive first and extract as
     root without `--absolute-names`.
   - The backups live in the port dir, never in a home folder, because the deploy changes nothing
     outside `/rots/<dir>`. `revert` does not touch them: it restores code only.
   - Without a password-less sudoers rule for `stop` and `start`, the test port asks for a password
     here as well; live always does.
10. **Prune world backups** (only with `--world-backup`, after a successful step 9). List
   `backups/deploy/` again and remove, as the deploy user, every world backup dated before the 10
   newest backup dates. A date counts once however many backups it has, so a day of several deploys
   never pushes an earlier day's backups out. Dates come from the file name, not the file time.
   It enters the folder and checks it the same way as step 9 first. Only exact
   `rots_world_YY_MM_DD[_N].tar.gz` names in that folder are ever removed (so not
   `.partial` files, `backups/daily` or `backups/weekly`), and never the backup just made. A failure
   here only warns: the deploy is done and the game is running.
11. **Close and report.** Always close the master connection (`ssh -S <socket> -O exit`) and delete the
   temp directory, including after a failure or Ctrl-C. Print either success with the tag name, or
   the failed step plus a revert hint:
   - envs with a backup: `scripts/deploy.py revert <env> <user>@<host> <ssh-port>`, with the
     equivalent server-side command printed underneath as a fallback.
   - coders: redeploy the previous commit.

## Code shape

One file, `scripts/deploy.py`, split into small functions with the pure parts separated from the
parts that run commands:

- **Env table**, **tag naming**, **help-file set and format check** — pure (the file set takes the
  `git ls-files` output and `consts.cpp` text as inputs).
- **Command builders** — pure functions returning argument lists / remote command strings for each
  step. Dry-run prints these.
- **Runner** — a thin class that runs a command locally, over the ssh master, or over sftp, and
  raises a `StepFailed(step, detail)` on non-zero exit. Tests substitute a fake runner.
- **`deploy(env, runner, dry_run)`** — the ordered steps, with the `finally` that closes the
  connection.

## Testing

**Automated** — `scripts/deploy_tests.py`, `unittest`, no network:

- Env table: every env's dir matches the path guard; only `4k` and `zzz-forge-test-4k` carry the
  big brother edit and only `test` the shutdown-level edit; coders has no backup; zzz envs have no tag prefix; only `live`, `test` and the zzz envs
  are approved; only `live` (`rotslive`) and `test` (`rotsbuilding`) have a restart
  service.
- Approval and restart: `deploy`/`revert` on 4k or coders (dry run included) and `--restart`
  on a zzz env stop with a usage error without calling the deploy or revert; `--restart` runs the
  sudo restart over a tty after the tag, never after a failed tag, and reports its own failure.
- Arguments: `<env> <user>@<host> <ssh-port>` all required, in that order; a missing argument, a
  login without `@` or with two, and a non-numeric port stop with a usage message; the parsed user,
  host, and port reach every ssh/sftp command.
- Tag naming: first of the day, `-2` when taken, `-3` when both are taken.
- Tag message help changes: changed files listed; `none`; `first tagged deploy`.
- Help-file set: `*_tbl` plus `help`; `help_tbl.old` excluded; untracked `_tbl` excluded; a new
  tracked `foo_tbl` included.
- Chapter parsing from a `consts.cpp` snippet.
- Format check: a clean file passes; `# ` passes; `#RRGGBB.` fails naming the line; missing `#~`
  fails; a chapter listed in `consts.cpp` but missing fails.
- Local pre-flight against a throwaway git repo: dirty tree stops; untracked `src/foo.o` stops;
  untracked `src/.remember/` passes; wrong branch stops for `live`, warns for `zzz-forge-test`.
- Command builders: path guard rejects `/rots/../etc` and similar; backup command skips `backup` and
  `backup.new`; sftp batch contains the source `put -r *` and one `put` per help file.
- Step order and early stop with a fake runner: a failure at step 3 runs no upload; the connection
  close runs on every failure path; coders issues no backup command; tags are created only on
  success.
- `--dry-run` output lists all steps for each env and invokes no remote command.

**Manual, against `/rots/zzz-forge-test` only** — Andrew present for the password. No run touches the
four real port dirs until Andrew says the script is proven. Prerequisite: `zzz-forge-test` has
`src`, `bin`, and `lib/text`.

1. `--dry-run` for all six envs; read the commands.
2. `deploy zzz-forge-test`: one password prompt, `sftp -b` reuses the master (the main assumption to
   confirm), backup replaced cleanly on a second run including `backup/lib-text`, help files match
   the checkout, build verified.
3. `deploy zzz-forge-test-4k`: `big_brother.h` on the server reads `0`; local file still `1`.
4. Make a file in the test `src` unwritable to the ssh user and confirm step 3 catches it before any
   change.
5. With a deliberately broken help table on the feature branch, confirm the deploy stops before the
   password prompt.
