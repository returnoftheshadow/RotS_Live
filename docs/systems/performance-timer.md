# Performance timer

Times every pulse of the game loop by step, logs the slow ones, reports hangs, and keeps hourly
numbers so one build can be compared with another. `gameoptions perf_timer 0` switches it off at
once, `1` switches it back on.

| File | What it holds |
|---|---|
| `src/pulse_timing/perf_stats.*` | The counters |
| `src/pulse_timing/perf_text.*` | Log lines, history rows and the `perf` screen |
| `src/pulse_timing/script_place.*` | Which script or mob program is running, for a hang's report |
| `src/perf_monitor.*` | The live timer: clock, log, file, players and network; `do_perf` |

## What is timed

`game_loop()` (`comm.cpp`) starts a pulse after its sleep and ends a step after each part of the
work: connections, input, delayed, commands, output, prompts. `GameHeartbeat::run_pass()` ends
zones, mobs, combat, hourly, fast, msdp, autosave and other. A world step counts only in pulses
where it was due. The sleep is never counted. The timer's own work, such as reading the connections
once a minute or writing the hourly row, counts as other.

## Log lines

| Line | When |
|---|---|
| `PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; 14 playing` | 100 ms or more; at most one per 10 seconds |
| `PERF: network slow for 9 of 14 playing: typical 310ms, usually 60ms` | At least 3 players, and half of those playing, 100 ms or more above their own usual; at most one per 10 minutes |
| `PERF: game is stuck, 5 seconds so far: command force, script #2709 line 12, in step: commands` | While a pulse is still running after 5 seconds |
| `PERF: game was stuck for 7200ms, then carried on ...` | When that pulse does finish |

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
off when the game is stuck. Its handler only reads numbers and writes one line.

## `lib/perf_history`

Tab separated, one row per real hour, plus one for the part hour at a clean stop. An hour with a
reboot in it has two rows.

| Column | Meaning |
|---|---|
| `time` | The hour the row covers, in server time |
| `build` | When the running program was built |
| `minutes` | Minutes of pulses timed |
| `players_avg`, `players_most` | Players in the game |
| `pulses`, `avg_ms`, `p99_ms`, `worst_ms` | 99% of pulses finished under `p99_ms`: to a tenth of a millisecond below 10 ms, to a whole one up to 250 ms |
| `slow`, `behind` | Pulses of 100 ms or more, and over 250 ms |
| `hangs`, `longest_hang_ms` | Hangs, counted only here |
| `memory_kb` | Memory in use when the row was written |
| `net_typical_ms`, `net_worst_ms`, `net_resent` | `-` if the network could not be read, as behind the proxy (`-x`), or nobody was playing |
| `<step>_avg_ms`, `<step>_worst_ms` | Average over the pulses the step ran in |

The 99% figure is never above the worst time. The `perf` screen rounds the 99% and worst pulse
figures up to what it shows, so "under" stays true; the file keeps three decimals.

## How long the numbers are kept

At least a month of everything must stay readable: a problem may be reported weeks after it happened.

- `lib/perf_history` grows by about 3 MB a year. The game never trims it.
- The `PERF:` lines (slow pulses, hangs, network) go to the game log. The start script keeps only the
  last 6 game logs, about 3 days on live, so it must also copy these lines to a file of their own.

Deploy step, once per port: in `autorun<port>`, after the other `fgrep` lines, add

    fgrep "PERF:" $DIR/syslog >> $DIR/log/perf
    echo "$(LC_ALL=C date '+%a %b %e %H:%M:%S') :: copied at restart" >> $DIR/log/perf

`log/perf` then holds only the timer's lines, added at each restart. Lines since the last restart are
still in `syslog`. The second line dates the lines above it: a `game is stuck` line has a time but no
date.

They can be added before the timer is deployed: until then the first finds nothing and the second only
notes each restart. Swap in an edited copy of the script rather than editing it in place, since it is
running. It takes effect at the next restart of the port's service; a reboot from in game keeps the old
script running.

### Trimming

`tools/trim_perf_logs.py <port folder>` shows what it would remove from those two files, and removes it
with `--apply`. It keeps 90 days, or `--days N`, never fewer than 31. Old rows are then gone for
comparing builds too. It refuses to remove anything within two minutes of the top of the hour, when the
game adds its row, so a scheduled run should start at about half past. Nothing runs it yet.

### This breaks if the nightly world sync is used

`scripts/nightly_world_sync.py` is not in use. If it ever is, it will overwrite or delete the coding
port's `lib/perf_history` every night, because it makes that port's `lib/` match the building port's.
Add `"/perf_history"` to its `LIB_EXCLUDES` first.

## Comparing builds

Let a build run for about a week. After a deploy, compare hours with a similar `players_avg`: first
`avg_ms` and `p99_ms`, then the steps that moved.

## Rules for changing it

It must never be able to crash the game. Keep no pointer to a character, object or connection: a
command can free the character who typed it. Allocate nothing. Treat every failure as a reading to
skip. `perf_stuck_alarm()` runs in a signal handler and may call nothing but `write()`.
