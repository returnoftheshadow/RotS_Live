# Performance timer

Times every pulse of the game loop by step, logs the slow ones, reports hangs, and keeps hourly
numbers so one build can be compared with another. To read the numbers, start at
[Finding the cause of a pause](#finding-the-cause-of-a-pause) or
[Comparing builds](#comparing-builds). `gameoptions perf_timer 0` switches it off at
once, `1` switches it back on.

| File | What it holds |
|---|---|
| `src/pulse_timing/perf_stats.*` | The counters |
| `src/pulse_timing/perf_text.*` | Log lines, history rows and the `perf` and `perf days` screens |
| `src/pulse_timing/script_place.*` | Which script or mob program is running, for a hang's report |
| `src/perf_monitor.*` | The live timer: clock, log, file, players, network and server; `do_perf` (level 93, as for shaping scripts) |

## What is timed

`game_loop()` (`comm.cpp`) starts a pulse after its sleep and ends a step after each part of the
work: connections, input, delayed, commands, output, prompts. `GameHeartbeat::run_pass()` ends
zones, mobs, combat, hourly, fast, msdp, autosave and other. A world step counts only in pulses
where it was due. The sleep is never counted, but a pulse that starts 100 ms or more after it was due
is counted as a late wake-up: the game was frozen while it slept. The timer's own work, such as reading the connections
once a minute or writing the hourly row, counts as other.

## Log lines

Each goes to the game log and to `lib/perf_log`.

| Line | When |
|---|---|
| `PERF: slow pulse 310ms (cpu 308ms): mobs 306ms (mob #1234 took 300ms, script #567 took 250ms); log writes 0ms; server: host took 0ms, disk wait 0ms or more in 12s; 9 playing` | 100 ms or more |
| `PERF: woke 850ms late; server: host took 840ms, disk wait 0ms or more in 20s; 14 playing` | A pulse started 100 ms or more after it was due |
| `PERF: writing the timer's own line took 2000ms; server: ...; 14 playing` | 100 ms or more; counted as a late wake-up |
| `PERF: network slow for 9 of 14 playing: typical 310ms, usually 60ms` | At least 3 players, and half of those playing, 100 ms or more above their own usual; at most one per 10 minutes |
| `PERF: game is stuck, 5 seconds so far: command force, script #2709 line 12, in step: commands` | While a pulse is still running after 5 seconds |
| `PERF: game was stuck for 7200ms, then carried on ...` | When that pulse does finish |

- Slow lines, and late lines, are written at most once per 10 seconds each, unless one is at least twice as
  long as the last one written. The next line says how many were left out.
- The two slowest steps are named, each with its slowest single action: a zone, a mob, a script, a mob
  program or a command. Every name has its own time, and one that took under 1 ms is left out. If the
  named action took much less than its step, many small ones added up.
- For typed commands the slowest typed line is named, with the slowest script that line ran.
- The server's figures cover the time since the last once-a-minute reading, which the line gives
  ("in 12s"), not only the pulse.
- Little processor time in a long pulse means it was waiting, for the disk for example.
- A command is named only by its own name, never its arguments or who typed it.
- If the "stuck" line has no "carried on" line after it, the game never recovered.
- Linux updates a connection's round-trip time only when data goes back and forth, so an idle
  player keeps their last one. The network line mostly reflects players who are active. Resent data
  counts from a connection's first reading, so a login's is left out. Connections from this machine
  (any 127.x.x.x address) are skipped.

## Hangs

A pulse of 5 seconds or more is a hang. It is counted only as a hang: the pulse count, averages,
99% figure, worst time and steps all leave it out, so one hang cannot distort a comparison.

The "stuck" line names the script and line (`scr`), or the mob and program number (`mdl`), that was
running, if any. A mob program that called another names the one it is in at the time. It comes from an alarm (SIGALRM) that each pulse sets and cancels, so it only goes
off when the game is stuck. Its handler only reads numbers and writes one line,
to the game log and to `lib/perf_log`.

## The screens

`perf` shows now, the last whole minute, and everything since boot. `perf days` shows the last 3 days side by
side from `lib/perf_history` and the hour in progress. `man wizard perf` explains both to staff.

In `perf days` a step has a row only if it once took 100 ms or more on one of the days. Log writes show
the longest single write; the file also has each hour's total.

## `lib/perf_history`

Tab separated, one row per real hour, plus one for the part hour at a clean stop. An hour with a
reboot in it has two rows. `-` means there is no figure: it could not be read, or there was nothing to measure. An
hour with only slow pulses has `-` for `avg_ms`, never 0, and so does a step's average when it did not run in a pulse
that was not slow. The `perf` screen shows `-` for the same reasons.

| Column | Meaning |
|---|---|
| `time` | The hour the row covers, in server time |
| `build` | When the running program was built |
| `minutes` | Minutes of pulses timed |
| `players_avg`, `players_most` | Players in the game |
| `pulses` | Pulses timed; a full hour has 14,400, and fewer means time was lost to pauses |
| `avg_ms` | Average pulse, leaving out slow ones |
| `p99_ms`, `worst_ms` | 99% of pulses finished under `p99_ms`: to a tenth of a millisecond below 10 ms, to a whole one up to 250 ms. Slow pulses count in both |
| `slow`, `behind` | Pulses of 100 ms or more, and over 250 ms |
| `hangs`, `longest_hang_ms` | Hangs, counted only here |
| `memory_kb` | Memory in use when the row was written |
| `net_typical_ms`, `net_worst_ms`, `net_resent` | `-` if the network could not be read, as behind the proxy (`-x`), or nobody was playing |
| `<step>_avg_ms`, `<step>_worst_ms` | The average is over the pulses the step ran in, leaving out slow ones; the worst counts them |
| `server_cpu_avg`, `server_cpu_worst` | Percent of the whole server's processors in use, by minute, whichever program used them |
| `game_cpu_avg`, `game_cpu_worst` | Percent of one processor this game used, by minute |
| `host_took_ms` | Time the hosting company's machine kept from the server, added up over its processors |
| `disk_wait_least_ms` | The least time some program on the server was waiting for the disk |
| `log_write_ms`, `log_write_worst_ms` | Time the game spent writing its log: the hour's total and the longest write |
| `late`, `late_worst_ms` | Late wake-ups and the longest |
| `slow_total_ms` | Time all the slow pulses took together |
| `<step>_runs` | How many pulses are behind `<step>_avg_ms` |
| `commit` | The commit the program was built from, or `unknown` |

The 99% figure is never above the worst time. The `perf` screen rounds the 99% and worst pulse
figures up to what it shows, so they stay true limits; the file keeps three decimals.

**The file can have more than one line of column names.** When a build adds columns, the game writes the new names
as a line of their own and its rows follow. Read each row by the names above it. New columns go at the end only,
because `perf days` relies on it. A disk that filled up can leave half a row, which has fewer columns.

Rows from builds before the `commit` column count slow pulses in their averages. Do not compare those averages with
later ones.

## Finding the cause of a pause

1. Find it: `grep '^2026-12-23 07:1' lib/perf_log`, and the hour's row in `lib/perf_history`.
2. **Look at the other ports first.** Live, building and coding share one server. If more than one paused in the
   same seconds, the server paused, not the game. A port without the timer shows it too: automatic zone reset lines
   in its game log come 3 seconds apart, so a longer gap is a pause.
3. If only one port paused, read its line:

| The line shows | Likely cause |
|---|---|
| `cpu` close to the pulse's time, and a mob, script or command that took most of it | That mob, script or command |
| `cpu` close to the pulse's time, and nothing that took most of it | Many small pieces of work in the step, or the host paused the server: Linux can count such a pause as the game's own |
| Low `cpu`, `log writes` close to the pulse's time | The disk, while the game wrote its log |
| Low `cpu`, `log writes` low | Another wait: a file being read or saved, or the server paused |
| `woke ... late` | The game was not working at all: the server paused, or other programs used all of it |

- **`host took`** well above 0 points to the hosting company. A low one does not clear it: hosts do not report every
  pause.
- **`disk wait`** high points to the disk. A low one does not clear it: Linux averages it over the processors, so it
  reads low while others are busy.

**With `gameoptions background_log 1`** the game no longer waits for its log, so a slow disk does not make a slow
pulse there. It still shows: `log writes` on the `perf` screen and the `log_write_worst_ms` column in
`lib/perf_history` count the log's own thread. On such a port, look there when another port paused. Its figures
also include `lib/last_cmds`, and count a batch of lines as one write, so do not compare them with a port that has
the option off.

### What is normal

From the test port on 2026-12-22 and 23, with 0 or 1 playing. Live has not been measured yet.

| Column | Normal hour |
|---|---|
| `avg_ms` | 1.5 to 2.5 |
| `p99_ms` | 18 to 29 |
| `worst_ms` | 36 to 90 |
| `slow` | 0 |
| `memory_kb` | 68,000 to 70,000 |

## How long the numbers are kept

At least a month of everything must stay readable: a problem may be reported weeks after it happened.

- `lib/perf_history` grows by about 5 MB a year.
- `lib/perf_log` gets every `PERF:` line (slow pulses, late wake-ups, hangs, network) as it is logged, with its full
  date. The game log has them too, but the start script keeps only the last 6 game logs, about 3 days
  on live. At worst, a slow line and a late one every 10 seconds all day, it grows by about 3 MB a day.

The game writes both files itself and never trims them, so nothing has to be set up on a port. To see
one day: `grep ^2026-12-20 lib/perf_log`.

### Trimming

`tools/trim_perf_logs.py <port folder>` shows what it would remove from those two files, and removes it
with `--apply`. It keeps 90 days, or `--days N`, never fewer than 31. Old rows are then gone for
comparing builds too. It refuses to remove anything within two minutes of the top of the hour, when the
game adds its row, so a scheduled run should start at about half past. Nothing runs it yet.

### This breaks if the nightly world sync is used

`scripts/nightly_world_sync.py` is not in use. If it ever is, it will overwrite or delete the coding
port's `lib/perf_history` and `lib/perf_log` every night, because it makes that port's `lib/` match the
building port's.
Add `"/perf_history"` and `"/perf_log"` to its `LIB_EXCLUDES` first.

## Comparing builds

Group rows by `commit`. Compare like with like:

- **The same port.** Test and live differ in players and world.
- **Hours with a similar `players_avg`**, and at least a day of them; a week is better.
- **Not the first hour after a boot**, and not hours with pauses the server caused.

Look at `avg_ms` and `p99_ms` first, then at the `<step>_avg_ms` that moved, then `game_cpu_avg` and `memory_kb`.
Memory that climbs day after day without a reboot is a leak.

An average of hourly averages is wrong when the hours differ in size. Weight `avg_ms` by `pulses - slow`, and
`<step>_avg_ms` by `<step>_runs`. This reads the file whatever columns it has, and compares commits:

```python
import collections

def number(row, name):
    try:
        return float(row[name])
    except (KeyError, ValueError):
        return None

names, rows = [], []
for line in open("lib/perf_history"):
    fields = line.rstrip("\n").split("\t")
    if fields[0] == "time":
        names = fields
    else:
        rows.append(dict(zip(names, fields)))

totals = collections.defaultdict(lambda: [0.0, 0.0])
for row in rows:
    average, pulses, slow = (number(row, name) for name in ("avg_ms", "pulses", "slow"))
    if None not in (average, pulses, slow) and "commit" in row:
        totals[row["commit"]][0] += average * (pulses - slow)
        totals[row["commit"]][1] += pulses - slow
for commit, (total, count) in totals.items():
    if count:
        print(commit, "average pulse %.3f ms over %.0f pulses" % (total / count, count))
```

`commit` comes from `src/build_commit.h`, which `scripts/deploy.py` uploads. Code uploaded by hand can carry the wrong
one: see [Running the Game](../Running%20the%20Game.md). The coding port and developers' builds show `unknown`.

## Rules for changing it

It must never be able to crash the game. Keep no pointer to a character, object or connection: a
command can free the character who typed it. Allocate nothing. Treat every failure as a reading to
skip. Never loop until a file ends without a limit: what is no ordinary file may not end. Add history columns at
the end only. `perf_stuck_alarm()` runs in a signal handler and may call nothing but `open()`,
`write()` and `close()`.
