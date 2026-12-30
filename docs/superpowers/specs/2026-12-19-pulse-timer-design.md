# Pulse timer (server performance tracking)

Status: approved by the user 2026-12-19, with the crash rule added. Built on
`feat/pulse-timer`; hang handling added at the user's request during the build.

## Why

Find performance problems we do not know about, see how the server runs today, and keep a
baseline so new code can be checked for slowdowns. Today the game loop works out how long each
pulse took, uses it to decide how long to sleep, and throws it away.

## Goals

1. Show how the server is running now, from inside the game.
2. Record every slow pulse and say which step was slow.
3. Keep hourly numbers across reboots, so one build can be compared with another.
4. Show whether lag is the network or the game.

## Not included

- Where along the internet route a delay is, or a record of any one player's connection.
- Graphs, outside monitoring services, messages to players.
- A test that compares two builds before a merge. Possible later step; it needs this timer first.

## Must not

- Crash the game, or make a crash worse. See "Crash safety".
- Slow the game itself. Only clock readings and fixed-size counters on a normal pulse.
- Flood the log.
- Record what players type, or name a player in any performance line.

## Approaches considered

- **Timer in the game, hourly file (chosen).** Real load, all three goals, no new software.
  Shows a slowdown only once the code runs on a server.
- **Test run comparing builds before merge.** Catches slowdowns earlier, but with fake players,
  and says nothing about live. Deferred.
- **Outside tool (New Relic, Netdata).** Cannot see which step inside the game was slow.

## What gets timed

Each pulse is 250 ms. The timer measures the work, not the sleep, as a total and by step:

- Loop (`game_loop()`, `comm.cpp`): connections, reading input, delayed actions, typed commands,
  sending output, prompts.
- World (`GameHeartbeat::run_pass()`, `game_heartbeat.cpp`): zones, mobs, combat, hourly update,
  fast update, MSDP, autosave, everything else.

It also notes processor time for the pulse. A long pulse with little processor time was waiting
on something, such as the disk or another program on the machine.

## Slow pulses

A pulse of 100 ms or more writes one log line (numbers made up):

    PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; 14 playing

- If typed commands were the slowest step, the line adds the slowest command's name, e.g.
  `commands 150ms (who)`. Only the name of a game command: never its arguments, the player, login
  input or editor text.
- At most one line every 10 seconds. The next line says how many were skipped. Every slow pulse
  still counts in the totals.

## Hangs

A pulse of 5 seconds or more is a hang, for example a script that loops.

- It must not upset the timer, and it must not change the numbers builds are compared by. It is
  counted only as a hang: the averages, 99% figure, worst time, slow count and steps leave it out.
- While the game is still stuck, the log gets one line saying where (numbers made up):

      23:41:07 :: PERF: game is stuck, 5 seconds so far: mob 1540 program 15, in step: mobs

- If it ends, a second line says how long it took. No second line means it never recovered.
- The timer reports a hang. It does not stop one.

## Network

Linux already keeps a round-trip time and a count of resent data for each connection. Once a
minute the game reads both (`TCP_INFO`) for everyone playing. It sends nothing extra to players.

- `perf` and the hourly line show the typical (middle) and worst round-trip time, and how much
  data was resent.
- One log line when many players slow down together: at least 3 players, and at least half of
  those playing, are 100 ms or more above their own usual time (numbers made up):

      PERF: network slow for 9 of 14 playing: typical 310ms, usually 60ms

  At most one such line every 10 minutes. One slow player alone is never logged.
- Live, building and coding all run without the proxy option (`-x`), checked 2026-12-19, so the
  game sees each player's own connection.
- With `-x`, every connection comes through the proxy and the times would look falsely fast, so
  this part is off and shows as "not available". The same on systems without `TCP_INFO`.
- Connections from the server machine itself are left out for the same reason.

## Hourly file

One line per real hour, added to `lib/perf_history`, and one for the part hour at a clean
shutdown or reboot. It holds: time, build, minutes covered, average and most players,
average / 99% / worst pulse, slow pulse count, pulses over 250 ms, memory, typical and worst
round-trip time, data resent, and each step's average and worst. Plain columns, so it opens in a
spreadsheet.

- About 24 short lines a day. `tools/trim_perf_logs.py` trims it by hand; a month is always kept.
- A crash loses at most the current hour. Slow pulse lines are already in the log.
- If the file cannot be written, log it once and carry on.

**Build name:** the game does not know its git commit, and the servers are deployed by copying
source. The line uses the date and time the running program was compiled. The deploy tags on
GitHub show which commit that was. No Makefile or deploy script change.

## Command

`perf`, immortals only. Numbers since the last reboot (made up here):

    Server performance since Sat Dec 19 05:00 (build Dec 12 21:40)
    Playing now: 14     Memory: 64 MB
    Pulses: average 3ms, 99% under 11ms, worst 182ms at 14:20
    Slow pulses (100ms or more): 2     Over 250ms: 0
    Network now: typical 62ms, worst 240ms

    Step             Average    Worst
    autosave            40ms    171ms
    mobs                 2ms     19ms
    combat               1ms      6ms

Steps are sorted by worst time. A step's average counts only the pulses in which it ran.

## Using it as a baseline

Let the current build run for about a week, then compare hours with similar player counts after
each deploy. Test port first, then live.

## Crash safety

- It keeps no pointer to a character, object or connection. A command can free the character who
  typed it, so only the command's number is kept.
- Its memory is fixed in size and set aside at boot. Nothing is allocated during a pulse.
- All text is built in fixed buffers with a length limit. Nothing it calls throws.
- Every failure (file, memory reading, network reading, clock) means "skip it", never "stop".
- Nothing runs inside a crash handler. One alarm handler reports a hang (see "Hangs"); it only
  reads numbers and writes one line.
- An off switch, `gameoptions perf_timer 0`, works at once without a reboot.

## Testing

- Unit tests with made-up times: averages, 99% figure, slow limit, log limit, hour rollover,
  file failure, and when the network line is and is not written.
- In game on a local server: the command, a forced slow pulse, the hourly line, the reboot line,
  and added network delay on the test connections.
- Memory checkers (ASan, UBSan) over the unit tests and a running server, then a soak run with
  players connecting, quitting and dropping.

## Left to the builder

Class and file names, exact columns, and how the 99% figure is kept in fixed memory.

## Before live

The group agrees first, since this changes the main loop.
