"""The `background_log` option: the server log and last_cmds written on a thread of their own."""

from __future__ import annotations

from pathlib import Path

import pytest

from rots_harness.characters import IMPLEMENTOR
from rots_harness.game_log import count_in_log, log_lines_holding, read_game_log, wait_for_log_count

pytestmark = [pytest.mark.scenario, pytest.mark.background_log]

# What the server logs when the thread starts (start_background_log, server_log.cpp).
STARTED_LINE = "Writing the logs in the background."
# What it logs when a service stop arrives (GameSignalSteps::stop, signals.cpp).
STOPPING_LINE = "Received SIGHUP, SIGINT, or SIGTERM.  Shutting down..."
# Where the last run's typed lines are kept at boot (prepare_server_process, server_startup.cpp).
CRASH_COMMANDS_FILE = "crash_cmds"
# Where the performance timer keeps one row for each hour and each stop (perf_monitor.cpp).
PERF_HISTORY_FILE = "perf_history"
# How many lines the implementor types: fewer than the 200 after which last_cmds starts over.
TYPED_LINES = 50


def stopped_server_log(run_dir: Path, boot_number: int) -> Path:
    """Return the log that restart() kept of an earlier boot, counted from 1."""
    return run_dir / f"game.boot-{boot_number}.log"


def log_write_times(lib_dir: Path) -> list[float]:
    """Return the milliseconds each row of the performance history gives to log writes."""
    lines = (lib_dir / PERF_HISTORY_FILE).read_text(encoding="latin-1").splitlines()
    column = lines[0].split("\t").index("log_write_ms")
    return [float(line.split("\t")[column]) for line in lines if "log_write_ms" not in line]


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR)
def test_a_service_stop_leaves_both_background_logs_whole(server) -> None:
    """Pins that `gameoptions background_log 1` loses no line, not even the last before a stop.

    The option waits for a reboot, so the first server starts no thread and the second does. On
    the second the implementor types numbered lines and the server is stopped at once with
    SIGTERM, as a service stop does. Its log then holds the line about the stop, and the third boot
    finds every typed line, in order, among the last run's commands. The performance timer counts
    the log's writes on both servers, with and without the thread. Nothing here draws.
    """
    implementor = server.login(IMPLEMENTOR.name)
    changed = implementor.command("gameoptions background_log 1")
    assert changed.contains("background_log"), changed.text
    assert count_in_log(server.handle.log_path, STARTED_LINE) == 0

    server.restart()
    wait_for_log_count(server.handle.log_path, STARTED_LINE, 1, exact=True)
    implementor = server.login(IMPLEMENTOR.name)
    typed = [f"say line {number}" for number in range(1, TYPED_LINES + 1)]
    for line in typed:
        implementor.command(line)

    server.restart()
    stopped_log = stopped_server_log(server.run_dir, 2)
    assert len(log_lines_holding(stopped_log, STOPPING_LINE)) == 1, read_game_log(stopped_log)[-2000:]

    kept = (server.lib_dir / CRASH_COMMANDS_FILE).read_text(encoding="latin-1").splitlines()
    kept_lines = [line.split(": ", 1)[1] for line in kept]
    assert [line for line in kept_lines if line.startswith("say line ")] == typed, kept

    write_times = log_write_times(server.lib_dir)
    assert len(write_times) >= 2, write_times
    assert all(milliseconds > 0 for milliseconds in write_times), write_times
