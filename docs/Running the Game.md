# Running the Game

The live, building, and coding ports on `<rotsmud.org>` run as `systemd`
services. Use `systemctl` to start, stop, or restart each port:

- `rotslive.service`
- `rotsbuilding.service`
- `rotscoding.service`

## Port Overview

| Purpose  | Port | Working Directory           | Autorun Script | Restart Command                         |
|----------|------|-----------------------------|----------------|-----------------------------------------|
| Live     | 3791 | `/rots/live-default3791`    | `autorun3791`  | `systemctl restart rotslive`            |
| Building | 4802 | `/rots/dev-building4802`    | `autorun4802`  | `systemctl restart rotsbuilding`        |
| Coding   | 4810 | `/rots/dev-coding4810`      | `autorun4810`  | `systemctl restart rotscoding`          |

Each directory follows the structure created by `make setup`:

```text
-- /rots/<port-directory>
   - backups
   - bin
   - core
   - levgen
   - lib
   - log
   - src
   - www
```

### Deploying Code to Test and Live

Use `scripts/deploy.py`. It backs up `src/`, uploads the source and help files, does a clean build and tags
the commit. `--dry-run` shows every step without doing any. Its header lists the options.

It also uploads `src/build_commit.h`, which tells the game which commit it was built from. `perf` and
`lib/perf_history` show it, so that performance can be compared between versions.

> [!WARNING] If you upload code by hand, delete `src/build_commit.h` on the server first, then run
> `make clean` before you compile. Otherwise the game reports the commit of the last scripted deploy, and
> its performance numbers are filed under the wrong version. Without the file the commit shows as unknown.

> [!IMPORTANT] Never commit `build_commit.h`, and do not copy it from one port to another.

### Deploying Code by Hand

Read the warning above first.

1. Upload the source via SFTP to the appropriate `src` directory.
2. In `src`, move the previous code base into the `backup/` folder after running `make clean` to avoid stale files.
3. Copy the new code into `src` and compile with `make all -j2`.
4. Restart the port so the changes take effect:
   - In-game: `shutdown reboot`
   - Or via shell: `systemctl restart <service-name>`

> [!NOTE] The coding port does not maintain backups; treat it as a scratch space for compilation and testing.

## Log Files

- The game log is what the game writes to standard error. The autorun script decides which file it goes to.
- `lib/last_cmds` holds up to the last 200 lines typed. At boot it becomes `lib/crash_cmds`.

By default the game waits for the disk at every line of both, so a stalled disk freezes the game.
`gameoptions background_log 1` gives them a thread of their own from the next reboot, and
`gameoptions background_log 0` goes back.

- Lines keep their order, and each still shows when it was logged.
- A shutdown, a reboot or a crash writes the waiting lines first. If the disk is stalled, a shutdown or reboot
  waits up to 60 seconds for it, and a memory crash up to 10. Lines not written by then are lost. Linux itself may
  keep the old process until the disk answers.
- `kill -9` loses the lines still waiting.
- If 4 MB is waiting, new lines are dropped. The log then says how many.
- Saving players still waits for the disk. So do a few rare error messages that go straight to standard error,
  such as those about account files. These can also appear before older lines.

## Restoring Characters (Live Port)

1. Change to the live working directory: `cd /rots/live-default3791`.
2. Enter the daily backups: `cd backups/daily`. Within this directory you will find:

```text
-- backups/daily
   - exploits/
   - players/
   - plrobjs/
```

> [!TIP] Daily backups are retained for 30 days.

> [!WARNING] `lib/accounts` is not in these backups. It holds each account's characters, their
> item files (`<name>.objects.json`) and bank vaults. Copy it by hand before a deploy that
> changes how those files are written.

1. Choose the correct archive:
   - `exploits/` for exploit logs
   - `players/` for player files
   - `plrobjs/` for player objects
2. Copy the desired archive to a temporary working directory in your home folder:

```bash
cp -v /rots/live-default3791/backups/daily/players/players-2026-02-01.tar.gz ~/temp/
```

1. Extract the archive inside the temp directory:

```bash
cd ~/temp
tar -xvzf players-2026-02-01.tar.gz ./
```

> [!INFO] Files extract relative to the original tree (e.g., `./rots/live-default3791/lib/players`).

1. Review or modify the restored files as needed, then copy them back into place:

```bash
sudo cp -v rots/live-default3791/lib/players/A-E/aahz.32 /rots/live-default3791/lib/players/A-E/
```

> [!IMPORTANT] Adjust the destination path to match the file type you are restoring.
