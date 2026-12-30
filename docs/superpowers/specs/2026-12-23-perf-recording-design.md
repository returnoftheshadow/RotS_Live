# Performance timer: record enough to act on

Follows `2026-12-19-pulse-timer-design.md`. Status: built and tested locally, guide included; not
yet reviewed as a whole or run on test.

## Why

In its first 38 hours on the test port the timer logged 8 slow pulses. It blamed `zones` for six, `mobs`
for one and `delayed` for one. Comparing the zone reset times in each port's game log showed that in three
of them, including the longest (4.0 s), the live, test and coding ports all paused together. The server
was stalling, not the game. The timer could not tell us that, and it could not name what was running.

After this change, a slow line and an hourly row should be enough to say which of these it was: the host, the
disk, something else on the server, our code, or the players' connections.

## What is added

### 1. Slow lines say more

    PERF: slow pulse 2595ms (cpu 0ms): zones 2594ms (zone #132 took 2594ms); log writes 2590ms; server: host took 0ms, disk wait 2600ms or more in 41s; 0 playing
    PERF: slow pulse 310ms (cpu 308ms): mobs 306ms (mob #1234 took 300ms, script #567 took 250ms); log writes 0ms; server: host took 0ms, disk wait 0ms or more in 12s; 9 playing

- **What was running:** the slowest single zone reset, delayed action, or mob script, program or command, with
  its own time, and the slowest script and command it ran, each with theirs if 1 ms or more. For typed
  commands, the slowest typed line and the script that line ran.
  Only numbers are kept, copied before the action starts, because a mob can be freed by its own action.
  A mob doing anything else, such as ordinary movement, is not timed, so that line says only `mobs`.
- **Log writes:** time spent writing to the game log during the pulse.
- **Server:** host-taken CPU time and disk wait since the last once-a-minute reading, and how long ago that was.

The name says what was running, not what was at fault. With high server readings, suspect the server.

### 2. Late wake-ups

The timer covers only the work in a pulse. A freeze while the game sleeps between pulses is not logged.
The loop already knows when each pulse should start, so the difference is one subtraction. At 100 ms or more:

    PERF: woke 850ms late; server: host took 840ms, disk wait 0ms or more in 20s; 14 playing

At most one per 10 seconds, like slow lines, except that a pause at least twice as long as the last one
logged is always logged: in testing, a 112 ms pause hid a 945 ms one. A pulse that follows an overrun is not
late.

A stall while the timer writes one of its own lines between pulses would show nowhere, so that is timed too. At
100 ms or more it counts as a late wake-up and gets one line, which never sets off another:

    PERF: writing the timer's own line took 2000ms; server: ...; 14 playing

### 3. Server readings

Read once a minute, and again for a slow or late line.

| Reading | From |
|---|---|
| Server CPU in use, and CPU time taken by the host | `/proc/stat` |
| Disk wait: the least time some program was waiting on the disk. Linux averages it over the processors, so it reads low while others are busy: a high figure points to the disk, a low one does not clear it | `/proc/pressure/io` |
| Game CPU | The clock the timer already uses |
| Server memory and load (screen only) | `/proc/meminfo`, `/proc/loadavg` |

Any that cannot be read shows as `-` or "unknown". The host may not report every freeze, so a missing
"host took" does not clear the host; comparing ports does.

### 4. New `lib/perf_history` columns

Added at the end of the row, so the existing columns keep their places.

| Column | Meaning |
|---|---|
| `server_cpu_avg`, `server_cpu_worst` | Percent, by minute |
| `game_cpu_avg`, `game_cpu_worst` | Percent of one processor, by minute |
| `host_took_ms`, `disk_wait_least_ms` | Totals for the hour, for the whole server |
| `log_write_ms`, `log_write_worst_ms` | Time spent writing the game log: total and longest |
| `late`, `late_worst_ms` | Late wake-ups |
| `slow_total_ms` | Total time of the slow pulses |
| `<step>_runs` | Runs behind each step's average (14 columns) |
| `commit` | The commit the build came from |

About 300 bytes more a row: the file grows by about 5 MB a year.

**Changed meaning:** `avg_ms` and `<step>_avg_ms` leave out slow pulses (100 ms or more), as they already
leave out hangs. One 2.6 s pause raised an hour's zones average from about 0.13 to 2.3 ms, which would look like a
code change. `p99_ms`, `worst_ms`, `slow` and `behind` still count them.

### 5. The `perf` screen

Each section says what time it covers, and everything under it is indented. Numbers here are made up.

    SERVER PERFORMANCE

    Right now
      Players       14 playing
      Network       62ms typical, 140ms worst

    Last minute
      Whole server  CPU 12%, memory 1.8 of 3.8 GB, load 0.19
      Game          CPU 2%, memory 64 MB
      Pulses        0.4ms average, 3.0ms worst
      Freezes       1 hang, longest 7200ms; 1 late wake-up, worst 2000ms    (only when there were any)
      Log writes    0.4ms in all, longest 0.1ms
      Stalls        host took 0ms, disk wait 0ms or more

    This boot: since Tue Dec 22 05:00 (15 hours)
      Build         Dec 21 21:40 (2cf0695d)
      Pulses        0.4ms average, 2.1ms for 99% of pulses, 182ms worst
      Worst pulse   Dec 22 14:20, autosave 171ms
      Slow pulses   2 took 100ms or more, 0 took over 250ms
      Late wake-ups 1, worst 850ms
      Hangs         0

      Step         Average     Worst  What it does
      ---------------------------------------------------------------------------
      autosave        85ms     171ms  Saving every player
      combat         1.0ms     1.0ms  Fighting

      Under 1ms: msdp, input

### 6. `perf days`

The last 3 days, today included, from `perf_history` plus the hour in progress. Average / worst.

    LAST 3 DAYS                (average / worst)

                    Sun Dec 20        Mon Dec 21        Today so far
      Players       11 / 19           12 / 22           14 / 21
      Server CPU    9% / 35%          11% / 88%         12% / 40%
      Game CPU      2% / 6%           2% / 9%           2% / 7%
      Game memory   62 / 64 MB        63 / 66 MB        63 / 64 MB
      Network       60 / 210ms        64 / 900ms        62 / 240ms
      Pulses        0.4 / 95ms        0.5 / 310ms       0.4 / 182ms
      Log writes    worst 5.0ms       worst 2590ms      worst 8.0ms
      Slow pulses   0                 14                2
      Late wake-ups 0                 3, worst 850ms    1, worst 1420ms
      Hangs         0                 0                 0
      Host took     0.1s              6.2s              0.3s
      Disk wait     1.0s              9.8s              1.2s

      Slow steps
      autosave                        85 / 171ms        80 / 160ms
      mobs                            0.3 / 290ms

Log writes show the longest single write.

A step has a row only if its worst time was 100 ms or more on one of the days, and a figure only on those
days. With no such step the section is left out. A day with no data shows `-`.

Both screens stay within 78 columns, are for level 93 and up as now, and leave slow pulses out of averages the
same way the file does. The `perf` help entry covers both.

### 7. The commit

`scripts/deploy.py` uploads `src/build_commit.h`, which names the commit it deploys, and the game uses it if it is
there. No Makefile or CMake change is needed, because each deploy uploads all of `src/` and builds it from clean. A
build without the file, such as a developer's or the coding port's, shows only the build date, and `unknown` in the
history file.

Source uploaded by hand leaves the last deploy's file in place; `docs/Running the Game.md` warns about it.

## Not in this change

- **File management:** monthly files, compression and trimming are tabled. `perf_log` and `perf_history` stay one
  file each and nothing is deleted.
- **Fixing the pauses.** This only records them.
- **Left out as too much:** a row per minute, every pulse, and reads of the game's memory from disk (ruled out for
  the pause we could check).

## Safety

The rules in `docs/systems/performance-timer.md` still hold: keep no pointer to a character, object or
connection, allocate nothing, skip any reading that fails. The hang alarm's handler gets no new work.
`gameoptions perf_timer 0` stops all of it.

The ports share no files and do not wait for each other. The disk writes are one row an hour plus the slow and
late lines; the test port already writes about 1,140 zone reset lines an hour to its game log.

## Checking it

1. **Unit tests** for each reading (good, missing, damaged), each line, the row and header, late wake-ups, and a
   mob freed by its own action.
2. **Cost:** time per pulse with the timer on and off, on the local server. If timing mobs costs too much, that
   part is cut back.
3. **In game** on the local server, with a memory-check build and a long run.
4. **Test port for about a week.** Look after a day and after a week: the `other` step (now about 0.014 ms
   average, 8 ms worst) must not grow, and test must not start pausing more than live.
5. **Live** after that.

The old `perf_history` can stay. When the columns change, the game writes the new names as a line of their own and
the new rows go under it; `perf days` reads each row by the names above it. Rows from the old build still have
slow pulses in their averages, so they do not compare with the new ones.

## The guide

`docs/systems/performance-timer.md` gets a section for reading the data: what each column means, what is normal,
how to tell the causes apart, comparing ports before blaming the game, and comparing builds fairly (same
machine, similar players, several hours).
