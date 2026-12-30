# Pulse Timer Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Time every game pulse by step, log slow ones, keep hourly numbers across reboots, and show them with an immortal `perf` command, without ever being able to crash the game.

**Architecture:** Pure counters (`perf_stats`) and pure text building (`perf_text`) know nothing about the game and hold most of the tests. A thin `perf_monitor` connects them to the loop, the log, the file and the connections. The game loop calls it at step boundaries.

**Tech Stack:** C++17, 32-bit, GoogleTest, existing `rots_net` socket layer. No new dependency.

**Spec:** `docs/superpowers/specs/2026-12-19-pulse-timer-design.md`

Line numbers are from release-frodo `fa016c00`.

## Global Constraints

- Work in a new worktree off release-frodo, branch `feat/pulse-timer`. Local commits only; no push.
- Slow pulse: 100 ms or more. Behind: over 250 ms. Slow line: at most one per 10 seconds.
- Network line: at least 3 players and at least half of those playing are 100 ms or more above their own usual; at most one per 10 minutes.
- Never log a player name, arguments, login input or editor text.
- Player-facing lines are 78 columns or less and end `\n\r`.
- **Crash rules, every task:**
  - Keep no `char_data`, `obj_data` or `descriptor_data` pointer after the function that received it returns.
  - No heap use and no `std::string` or stream in `perf_*` files. Text goes into caller buffers with `snprintf`. Use C `FILE*`.
  - Do not mark anything `noexcept` to hide a throw: a throw there ends the game.
  - Check every index, divisor, `localtime()` result and system call result. On failure, skip.
  - Durations are `int64_t` microseconds. Do not use `std::clock()`: its 32-bit count wraps after about 36 minutes of processor time.
  - Call nothing from `diesig`, `checkpointing` or any other signal handler.
- Format only changed lines' files with `clang-format -style=WebKit`; never bare `make format`.
- New `.cpp` files go in both `src/Makefile` SOURCES and `src/CMakeLists.txt` (server sources); tests go in `src/CMakeLists.txt`. No other build change.

## Review Focus

1. A command that frees its own character or closes its connection (`quit`, a death, `purge`) while being timed: nothing is read from it afterwards. Test in Task 3.
2. `perf` typed in the first second after boot, with no completed pulse: shows zeros, no divide by zero. Test in Task 2.
3. The system clock jumping backwards or over an hour: one hourly row at most, limits unaffected. Test in Task 4.
4. `lib/perf_history` unwritable or the disk full: one log line, the game carries on. Test in Task 4.
5. A player whose connection dies between the list walk and the network reading: that player is skipped. Test in Task 5.

## Files

| File | Responsibility |
|---|---|
| `src/perf_stats.h/.cpp` | Steps, counters, 99% figure. No game headers |
| `src/perf_text.h/.cpp` | Log lines, hourly row, `perf` screen, log limiter. No game headers |
| `src/perf_monitor.h/.cpp` | The live monitor: clock, log, file, player and network readings, `do_perf` |
| `src/net/rots_net.*` | `read_connection_quality()` |
| `src/comm.cpp`, `src/game_heartbeat.cpp` | Step boundaries |
| `src/interpre.cpp` | Command number note; command 256 |
| `src/signals.cpp` | Last hourly row on a service stop |
| `src/game_boot_options.*` | `perf_timer` switch |

---

### Task 1: Counters

**Files:** Create `src/perf_stats.h`, `src/perf_stats.cpp`, `src/tests/perf_stats_tests.cpp`; modify both build lists.

**Interfaces (Produces):**
```cpp
enum class PerfStep { Connections, Input, Delayed, Commands, Output, Prompts,
    Zones, Mobs, Combat, Hourly, Fast, Msdp, Autosave, Other, Count };
constexpr int PERF_STEP_COUNT = static_cast<int>(PerfStep::Count);
constexpr int64_t PERF_SLOW_US = 100000;
constexpr int64_t PERF_BEHIND_US = 250000;

struct PulseSample {              // one pulse; trivially copyable
    int64_t total_us, cpu_us;     // cpu_us is -1 when it cannot be read
    int64_t step_us[PERF_STEP_COUNT];
    bool step_ran[PERF_STEP_COUNT];
};
class PerfWindow {                // since boot, or one hour; fixed size
public:
    void clear();
    void add(const PulseSample& sample, time_t when);
    uint32_t pulses() const;  uint32_t slow() const;  uint32_t behind() const;
    int64_t average_us() const;  int64_t worst_us() const;  time_t worst_when() const;
    int percentile_99_ms() const;            // "99% under N ms"
    int64_t step_average_us(PerfStep) const; // over pulses in which it ran
    int64_t step_worst_us(PerfStep) const;
    bool step_ever_ran(PerfStep) const;
};
```

- [ ] **Step 1: Write failing tests** (`PerfWindow.*`):
  - `EmptyWindowIsAllZero`: every getter returns 0 or false.
  - `AverageAndWorst`: 2 ms, 4 ms, 182 ms gives average 62666 us, worst 182000 us, and the time of the third.
  - `SlowAndBehindLimits`: 99999 us is not slow; 100000 is slow; 250000 is not behind; 250001 is.
  - `NinetyNinePercent`: 990 pulses of 3 ms and 10 of 50 ms gives 4; 980 and 20 gives 51.
  - `NinetyNinePercentPastTheTable`: all pulses 5 s gives 5000, the worst, not an index past the table.
  - `StepAverageCountsOnlyPulsesItRan`: autosave 40 ms in 1 of 100 pulses averages 40000.
  - `NegativeTimesCountAsZero` and `BadStepReturnsZero` (`PerfStep::Count`).
- [ ] **Step 2: Run** `scripts/rots-docker.sh test --gtest_filter='PerfWindow.*'`. Expected: does not compile, no `perf_stats.h`.
- [ ] **Step 3: Implement.** The 99% figure uses a fixed table of 1 ms buckets, 0 to 250, plus one for anything longer; it returns the upper edge of the bucket that reaches 99%, or the worst time for the last one.
- [ ] **Step 4: Run again.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(perf): fixed-size pulse counters`.

### Task 2: Text and log limit

**Files:** Create `src/perf_text.h`, `src/perf_text.cpp`, `src/tests/perf_text_tests.cpp`; modify both build lists.

**Interfaces (Consumes):** Task 1. **(Produces):**
```cpp
struct PerfNetwork { bool available; int playing, slowed, typical_ms, worst_ms, usual_ms; uint32_t resent; };
struct PerfPlayers { int now, most; double average; };
class LogLimiter {   // steady-clock microseconds, so a clock change cannot affect it
public:
    explicit LogLimiter(int64_t gap_us);
    bool allow(int64_t now_us, uint32_t* skipped_before);
};
const char* perf_step_name(PerfStep);   // "?" for a bad step
// Each returns false and leaves an empty string if size is 0 or out is null; long text is cut.
bool perf_slow_line(char* out, size_t size, const PulseSample&, const char* command, int playing, uint32_t skipped);
bool perf_network_line(char* out, size_t size, const PerfNetwork&);
bool perf_history_header(char* out, size_t size);
bool perf_history_row(char* out, size_t size, time_t when, const char* build, int minutes,
    const PerfWindow&, const PerfPlayers&, long memory_kb, const PerfNetwork&);
bool perf_screen(char* out, size_t size, time_t since, const char* build,
    const PerfWindow&, int playing, long memory_kb, const PerfNetwork&);
```

- [ ] **Step 1: Write failing tests** (`PerfText.*`, `LogLimiter.*`) for these exact lines:
  - `PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; 14 playing` (two slowest steps of 1 ms or more)
  - `PERF: slow pulse 152ms (cpu 150ms): commands 150ms (who); 14 playing` (command shown only when commands is slowest)
  - the same with a null command: `commands 150ms (shaping, text or menu)`
  - with 4 skipped, ends `; 14 playing; 4 more slow pulses not logged`; with cpu -1, `(cpu unknown)`
  - `PERF: network slow for 9 of 14 playing: typical 310ms, usually 60ms`
  - `ScreenOnAnEmptyWindow` contains `Pulses: none timed yet` and no `nan` or `inf`
  - `ScreenMatchesTheSpec` compares the spec's `perf` sample; every line 78 columns or less
  - `NetworkUnavailable` shows `Network: not available`
  - `HeaderAndRowHaveTheSameColumnCount` (tab separated)
  - `TinyBuffersAreSafe`: every function with sizes 0, 1 and 10 ends in NUL and writes nothing past the size (check a guard byte)
  - `LimiterAllowsOneEveryGap`: allowed at 0, refused at 9.9 s, allowed at 10 s with `skipped_before` 1.
- [ ] **Step 2: Run** with `--gtest_filter='PerfText.*:LogLimiter.*'`. Expected: does not compile.
- [ ] **Step 3: Implement** with one private append helper that tracks the space left; every function uses it. The screen omits steps that never ran and sorts by worst time in a local fixed array.
- [ ] **Step 4: Run again.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(perf): log lines, history row and perf screen text`.

### Task 3: Time the loop and log slow pulses

**Files:** Create `src/perf_monitor.h`, `src/perf_monitor.cpp`, `src/tests/perf_monitor_tests.cpp`; modify `src/comm.cpp` (`run_typed_commands`, `game_loop`), `src/game_heartbeat.cpp` (`run_pass`), `src/interpre.cpp:1432`, `src/game_boot_options.*`, both build lists.

**Interfaces (Produces):**
```cpp
void perf_begin_pulse();            // does nothing for the whole pulse when perf_timer is 0
void perf_end_step(PerfStep step);  // charges the time since the last boundary to step
void perf_end_pulse();              // closes the sample, adds it to both windows, may log
void perf_begin_command();
void perf_note_command(int cmd);    // first note after perf_begin_command() wins
void perf_end_command();
const char* perf_command_name(int cmd);  // null unless 1 <= cmd <= table size
struct PerfClock { int64_t (*steady_us)(); int64_t (*cpu_us)(); time_t (*wall)(); };
void perf_set_clock_for_tests(const PerfClock*);  // null restores the real clock
void perf_reset_for_tests();
const PerfWindow& perf_since_boot();
```

Rules:

| Case | Result |
|---|---|
| `perf_end_step`, `perf_end_pulse` or command calls with no open pulse (unit tests, delayed actions) | no effect |
| Step ended twice in one pulse | times add up |
| Nested command (`force`, `order`) | the typed command's name is kept |
| `/` shaping line, editor text, login menu | no command number, so no name |
| `perf_timer` turned off mid-pulse | this pulse finishes, the next is not timed |
| Processor time unavailable (Windows) | -1 |

- [ ] **Step 1: Write failing tests** (`PerfMonitor.*`) with a fake clock, one per table row, plus:
  - `SlowPulseLogsOneLine`: capture stderr; a 182 ms pulse gives one `PERF:` line, a 99 ms pulse none.
  - `CommandThatFreesItsCharacter`: run `perf_begin_command`, `perf_note_command(1)`, free a heap `char_data` as the command would, `perf_end_command`, `perf_end_pulse`; passes under ASan.
  - `CommandNameBounds`: 0, -1, 350 and 100000 give null; the number of `look` gives `look`.
  - `HeartbeatWithoutAPulseIsUnchanged`: existing `GameHeartbeatTest` still passes unmodified.
- [ ] **Step 2: Run** with `--gtest_filter='PerfMonitor.*:GameHeartbeat*'`. Expected: does not compile.
- [ ] **Step 3: Implement the monitor** as file-local state in `perf_monitor.cpp`. Processor time is `clock_gettime(CLOCK_PROCESS_CPUTIME_ID)`. Add option `perf_timer`, default 1, range 0-1, no reboot needed.
- [ ] **Step 4: Wire the loop.** In `game_loop`: `perf_begin_pulse()` right after `wait_for_next_pulse` returns true; `perf_end_step` after each step (accept, close failed and close finished are `Connections`); `perf_end_pulse()` after `heartbeat.run_pass()`. In `run_pass`: `perf_end_step` after each update's own `if` body, so a step counts only when it ran; damage meters, idle checks, skill timer, deadlines and usage are `Other`. In `run_typed_commands`: begin and end around the block that handles one line; the end call uses nothing from `point`. In `command_interpreter`: `perf_note_command(cmd)` just before the `command_pointer` call at line 1472.
- [ ] **Step 5: Run the same tests, then the full suite.** Expected: PASS; no existing test changes.
- [ ] **Step 6: Commit** `feat(perf): time each pulse and log the slow ones`.

### Task 4: Hourly history

**Files:** Modify `src/perf_monitor.*`, `src/comm.cpp` (`save_players_before_shutdown` caller), `src/signals.cpp` (`GameSignalSteps::stop`), `.gitignore` (`lib/perf_history`), `src/tests/perf_monitor_tests.cpp`.

**Interfaces (Produces):**
```cpp
void perf_finish();   // writes the part hour, once; later calls do nothing
void perf_set_history_path_for_tests(const char* path);  // default "perf_history", inside lib/
const char* perf_build_text();  // "Dec 12 21:40" from /proc/self/exe's modified time, else "unknown"
long perf_memory_kb();          // from /proc/self/statm, else 0
```

- [ ] **Step 1: Write failing tests** with the fake clock and a temporary file:
  - `RowWhenTheHourChanges`: header plus one row; `NoSecondHeader` on an existing file.
  - `ClockBackwards` and `ClockJumpsFiveHours`: one row each, and the next pulse writes none.
  - `FinishWritesThePartHourOnce`: two `perf_finish()` calls, one row, minutes covered correct.
  - `FinishWithNoPulses`: no row, no crash.
  - `UnwritablePathLogsOnce`: path in a missing folder, two hour changes, one `SYSERR` line, the hour still clears.
  - `FullDisk`: path `/dev/full`, same result.
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.** The hour is `wall / 3600`; any change closes it. Open for append, write, check `fwrite` and `fclose`, never retry. Player count is sampled once a minute from `descriptor_list` within one function. In `stop()`, call `perf_finish()` after `save_everything_for_stop()`, so a fault here cannot cost a save; in `game_loop`, after `save_players_before_shutdown()`.
- [ ] **Step 4: Run again, then the full suite.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(perf): hourly history that survives reboots`.

### Task 5: Network readings

**Files:** Modify `src/net/rots_net.h`, `rots_net_posix.cpp`, `rots_net_winsock.cpp`, `src/net/tests/rots_net_tests.cpp`, `src/structs.h` (`descriptor_data`), `src/perf_monitor.*`, `src/tests/perf_monitor_tests.cpp`.

**Interfaces (Produces):**
```cpp
// rots_net: false if the system cannot say. same_machine: loopback, or peer address == own address.
struct ConnectionQuality { uint32_t round_trip_us; uint32_t total_resent; bool same_machine; };
bool read_connection_quality(SocketType socket_handle, ConnectionQuality* out_quality);
// descriptor_data, zero at creation, never saved:
int perf_usual_ms; int perf_readings; uint32_t perf_resent_seen;
// perf_monitor: pure decision, tested without sockets
struct PlayerReading { int now_ms, usual_ms, readings; };
PerfNetwork perf_judge_network(const PlayerReading* readings, int count);
bool perf_network_is_slow(const PerfNetwork&);
```

- [ ] **Step 1: Write failing tests:**
  - `rots_net`: a connected local pair reads true with `same_machine` true; an invalid, closed or non-TCP handle reads false and leaves zeros.
  - `PerfNetwork.*`: 9 of 14 slowed is slow; 2 of 2 is not; 3 of 7 is not; 3 of 6 is; 99 ms above usual is not slowed, 100 is; fewer than 5 readings never counts as slowed; 0 players gives `typical_ms` 0.
  - `DeadConnectionIsSkipped`: a descriptor with a closed handle in `descriptor_list`.
  - `ProxyModeIsNotAvailable`: `has_proxy` 1.
- [ ] **Step 2: Run** both test programs. Expected: does not compile.
- [ ] **Step 3: Implement.** Linux: `getsockopt(TCP_INFO)` into a zeroed struct, and return false unless the returned length covers `tcpi_total_retrans`. Apple and Windows return false. Once a minute, walk `descriptor_list` for playing connections, at most 256 readings in a local array. Usual is a running average, 7/8 old and 1/8 new, updated after judging. If the resent count goes down, count 0.
- [ ] **Step 4: Run again, then the full suite.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(perf): typical and worst round-trip times`.

### Task 6: The `perf` command

**Files:** Modify `src/perf_monitor.*` (`ACMD(do_perf)`), `src/interpre.cpp` (name after `"restyle"`, `COMMANDO(256, POSITION_DEAD, do_perf, LEVEL_IMMORT, TRUE, 0, FULL_TARGET, FULL_TARGET, 0)`), `lib/text/wizh_tbl`, `docs/README.md`; create `docs/systems/performance-timer.md`; test in `src/tests/perf_monitor_tests.cpp`.

- [ ] **Step 1: Write failing tests:** `PerfCommandIsNumber256` (table name and pointer agree), `PerfCommandIgnoresMobs`, `PerfCommandWhenSwitchedOff` (says `The performance timer is off (gameoptions perf_timer).`).
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.** Check that no existing command or social used by immortals is hidden by `perf`. Add the help entry beside `gameoptions`, and the docs page with the file's columns and how to compare builds.
- [ ] **Step 4: Run again.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(perf): perf command, help and docs`.

### Task 7: Prove it is safe

Long runs need the user's go-ahead first: say what and how long.

- [ ] **Step 1:** `make clean`, then both builds (Makefile and CMake). Full unit suite, then again with ASan and UBSan. Expected: no new failure or report against a clean release-frodo.
- [ ] **Step 2: In game, port 4071, ASan build.** `perf` right after boot; a slow command (`savebench`) gives one `PERF:` line naming it and no arguments; quit, drop the link, die, `purge` and `force` while timed; switch off and on; `shutdown`, `shutdown reboot` and SIGTERM each leave one last row; `chmod` the history file away and back.
- [ ] **Step 3: Network.** Add 300 ms to three test connections with `tc netem` in a container started with `NET_ADMIN`. Expected: one network line, then none for 10 minutes.
- [ ] **Step 4: Cost.** On an idle machine, time one million empty pulses with all steps. Expected: under 50 microseconds each. Report the number.
- [ ] **Step 5: Soak** the final build with connecting, quitting and dropping players. Expected: no crash, no ASan report, no memory growth from the timer.
- [ ] **Step 6:** Report results to the user. Push and PR only when asked.
