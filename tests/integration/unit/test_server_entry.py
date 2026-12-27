from __future__ import annotations

import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator, Optional

import pytest

# The integration conftest.py, which pytest has already loaded as the module conftest.
import conftest
from rots_harness.characters import IMPLEMENTOR, CharacterSet
from rots_harness.crashmonitor import REBOOT_ENDING, SHUTDOWN_ENDING, CrashMonitor, OwnShutdownEnding
from rots_harness.launcher import LocalProcessLauncher, ServerHandle
from rots_harness.telnet_profile import SILENT_CLIENT, TelnetClientProfile
from rots_harness.timecontrol import REAL_TIME_SCHEDULE

# An entry token as the harness binary's ready line gives it.
ENTRY_TOKEN = "54a5c0ffee0123456789abcdef012345"
# The entry token the server a restart() boots gives: each run of the harness binary has its own.
RESTARTED_ENTRY_TOKEN = "0123456789abcdef0123456789abcdef"
# The random seed the test's servers start with.
RUN_SEED = 7


@dataclass(frozen=True)
class FakeMarker:
    """A marker as get_closest_marker returns it; schedule_for reads only its arguments."""

    # The marker's positional arguments.
    args: tuple


class FakeNode:
    """A collected test carrying the given markers by name."""

    def __init__(self, markers: dict[str, FakeMarker]) -> None:
        # The test's markers by name.
        self._markers = markers
        # The test's node id, which a failure names.
        self.nodeid = "test_fake.py::test_fake"

    def get_closest_marker(self, name: str) -> Optional[FakeMarker]:
        return self._markers.get(name)


@dataclass
class FakeRequest:
    """A fixture request whose node carries the given markers."""

    # The test being set up.
    node: FakeNode


def schedule_for_markers(**markers: tuple) -> Optional[str]:
    """Return what conftest.schedule_for gives a test carrying markers.

    Each marker is given by name with its arguments.
    """
    request = FakeRequest(FakeNode({name: FakeMarker(args) for name, args in markers.items()}))
    return conftest.schedule_for(request)  # type: ignore[arg-type]


def test_a_test_without_markers_runs_the_harness_binary_with_the_real_time_schedule() -> None:
    assert schedule_for_markers() == REAL_TIME_SCHEDULE


def test_a_real_login_test_runs_plain_ageland() -> None:
    assert schedule_for_markers(real_login=()) is None


def test_a_schedule_marker_names_the_harness_schedule() -> None:
    assert schedule_for_markers(schedule=("affect-hours",)) == "affect-hours"


def test_a_test_with_both_markers_fails_naming_real_login() -> None:
    with pytest.raises(pytest.fail.Exception, match="real_login"):
        schedule_for_markers(schedule=("affect-hours",), real_login=())


class CleanMonitor:
    """Stands in for CrashMonitor: finds no problem after a stop."""

    def check_after_stop(self) -> list[str]:
        return []


class StoppingLauncher:
    """Stands in for the launcher restart() stops the old server with: records what it stopped."""

    def __init__(self) -> None:
        # The handles stop() was given, in order.
        self.stopped: list[object] = []

    def stop(self, handle: object) -> None:
        self.stopped.append(handle)


class RecordingSession:
    """Stands in for GameSession: records its constructor's entry token and whether login() ran."""

    # Every session constructed, in order.
    created: list["RecordingSession"] = []

    def __init__(
        self,
        handle,
        character_name: str,
        email: str,
        password: str,
        transcript_dir: Path,
        client: TelnetClientProfile = SILENT_CLIENT,
        entry_token: Optional[str] = None,
    ) -> None:
        # The character the session plays.
        self.character_name = character_name
        # The entry token HarnessServer.login handed over.
        self.entry_token = entry_token
        # Whether login() was called.
        self.logged_in = False
        # Whether close() was called.
        self.closed = False
        RecordingSession.created.append(self)

    def login(self) -> None:
        self.logged_in = True

    def close(self) -> None:
        self.closed = True


def harness_server(
    entry_token: Optional[str], schedule: Optional[str], time_control: object = None, launcher: object = None
) -> conftest.HarnessServer:
    """Return a HarnessServer for the implementor with no running server behind it."""
    return conftest.HarnessServer(
        handle=None,  # type: ignore[arg-type]
        lib_dir=Path("lib"),
        run_dir=Path("run"),
        character_set=CharacterSet((IMPLEMENTOR,)),
        monitor=CleanMonitor(),  # type: ignore[arg-type]
        launcher=launcher,  # type: ignore[arg-type]
        seed=RUN_SEED,
        time_control=time_control,  # type: ignore[arg-type]
        schedule=schedule,
        entry_token=entry_token,
    )


@pytest.mark.parametrize("entry_token", [ENTRY_TOKEN, None])
def test_login_hands_the_servers_entry_token_to_the_session(
    monkeypatch: pytest.MonkeyPatch, entry_token: Optional[str]
) -> None:
    monkeypatch.setattr(conftest, "GameSession", RecordingSession)
    monkeypatch.setattr(RecordingSession, "created", [])
    server = harness_server(entry_token, REAL_TIME_SCHEDULE if entry_token else None)
    game_session = server.login("Testimm")
    assert [created.entry_token for created in RecordingSession.created] == [entry_token]
    assert game_session.logged_in
    assert server.sessions == [game_session]


def test_advance_hours_on_a_real_time_server_fails_naming_the_schedule_marker() -> None:
    server = harness_server(ENTRY_TOKEN, REAL_TIME_SCHEDULE, time_control=object())
    with pytest.raises(pytest.fail.Exception, match=r"needs @pytest\.mark\.schedule"):
        server.advance_hours(1)


def test_advance_hours_on_plain_ageland_fails_naming_the_schedule_marker() -> None:
    server = harness_server(None, None)
    with pytest.raises(pytest.fail.Exception, match=r"needs @pytest\.mark\.schedule"):
        server.advance_hours(1)


@pytest.mark.parametrize(
    ("schedule", "expected_entry_token"),
    [(REAL_TIME_SCHEDULE, RESTARTED_ENTRY_TOKEN), ("affect-hours", RESTARTED_ENTRY_TOKEN), (None, None)],
)
def test_restart_starts_the_same_binary_and_takes_the_new_servers_entry_token(
    monkeypatch: pytest.MonkeyPatch, schedule: Optional[str], expected_entry_token: Optional[str]
) -> None:
    started_schedules: list[Optional[str]] = []

    def fake_start_on_a_free_port(
        _launcher: object, _run_dir: Path, _lib_dir: Path, _seed: int, *, schedule: Optional[str]
    ) -> str:
        started_schedules.append(schedule)
        return "new handle"

    def fake_start_time_control(
        _launcher: object, _handle: object, _schedule: str, _run_dir: Path
    ) -> tuple[object, str]:
        return object(), RESTARTED_ENTRY_TOKEN

    monkeypatch.setattr(conftest, "start_on_a_free_port", fake_start_on_a_free_port)
    monkeypatch.setattr(conftest, "start_time_control", fake_start_time_control)
    monkeypatch.setattr(conftest, "set_aside_logs", lambda *_arguments: None)
    monkeypatch.setattr(conftest, "CrashMonitor", lambda _handle, expected: CleanMonitor())
    old_entry_token = ENTRY_TOKEN if schedule is not None else None
    launcher = StoppingLauncher()
    server = harness_server(old_entry_token, schedule, launcher=launcher)
    server.handle = "old handle"  # type: ignore[assignment]

    server.restart()

    assert launcher.stopped == ["old handle"]
    assert started_schedules == [schedule], "the restarted server runs the binary and schedule the first one did"
    assert server.handle == "new handle"
    assert server.entry_token == expected_entry_token
    assert server.boots == 2


def test_a_stop_closes_the_sessions_and_a_restart_after_it_stops_nothing_more(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(conftest, "start_on_a_free_port", lambda *_arguments, **_keywords: "new handle")
    monkeypatch.setattr(conftest, "set_aside_logs", lambda *_arguments: None)
    monkeypatch.setattr(conftest, "CrashMonitor", lambda _handle, expected: CleanMonitor())
    monkeypatch.setattr(conftest, "GameSession", RecordingSession)
    launcher = StoppingLauncher()
    server = harness_server(None, None, launcher=launcher)
    server.handle = "old handle"  # type: ignore[assignment]
    game_session = server.login(IMPLEMENTOR.name)

    server.stop()
    server.stop()
    assert server.stopped
    assert game_session.closed
    assert server.sessions == []

    server.restart()
    assert not server.stopped
    assert launcher.stopped == ["old handle"]


def test_a_stop_that_shows_a_problem_fails_the_test() -> None:
    server = harness_server(None, None, launcher=StoppingLauncher())
    shutdown_problems = ["unexpected SYSERR: lost a file"]
    server.monitor.check_after_stop = lambda: shutdown_problems  # type: ignore[method-assign]
    with pytest.raises(pytest.fail.Exception, match="lost a file"):
        server.stop()

    assert server.crash_detected


# A server's log, then its exit: the program FakeServers.start runs with its two arguments.
FAKE_SERVER_PROGRAM = "import sys; sys.stderr.write(sys.argv[1]); sys.stderr.flush(); sys.exit(int(sys.argv[2]))"
# A server that never ends by itself: it waits for its input, which only a stop closes.
WAITING_SERVER_PROGRAM = "import sys; sys.stdin.read()"


class ClosableTimeControl:
    """Stands in for TimeControl: records whether close() was called."""

    def __init__(self) -> None:
        # Whether close() was called.
        self.closed = False

    def close(self) -> None:
        self.closed = True


class FakeServers:
    """Starts real processes that stand in for a server, and ends them after the test."""

    def __init__(self, run_dir: Path) -> None:
        # Holds each server's game.log.
        self._run_dir = run_dir
        # Every process started.
        self._processes: list[subprocess.Popen] = []

    def start(self, program: str, *arguments: str) -> conftest.HarnessServer:
        """Return a HarnessServer with a real launcher and monitor over a process running program."""
        log_path = self._run_dir / "game.log"
        with log_path.open("wb") as log_file:
            process = subprocess.Popen(
                [sys.executable, "-c", program, *arguments], stdin=subprocess.PIPE, stderr=log_file
            )
        self._processes.append(process)
        server = harness_server(
            None, None, time_control=ClosableTimeControl(), launcher=LocalProcessLauncher(self._run_dir)
        )
        server.handle = ServerHandle("127.0.0.1", 1, log_path, process)
        server.monitor = CrashMonitor(server.handle)
        return server

    def end(self) -> None:
        """Kill whatever still runs."""
        for process in self._processes:
            if process.poll() is None:
                process.kill()
                process.wait()


@pytest.fixture
def fake_servers(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Iterator[FakeServers]:
    """Yield the FakeServers of one test, whose sessions are RecordingSessions."""
    monkeypatch.setattr(conftest, "GameSession", RecordingSession)
    servers = FakeServers(tmp_path)
    yield servers
    servers.end()


def logged(message: str) -> str:
    """Return message as the server's log() writes it."""
    return f"Sat Dec 26 22:00:00 :: {message}\n"


@pytest.mark.parametrize(("reboot", "ending"), [(False, SHUTDOWN_ENDING), (True, REBOOT_ENDING)])
def test_an_own_shutdown_leaves_the_server_stopped_as_stop_does(
    monkeypatch: pytest.MonkeyPatch, fake_servers: FakeServers, reboot: bool, ending: OwnShutdownEnding
) -> None:
    server = fake_servers.start(FAKE_SERVER_PROGRAM, logged(ending.final_message), str(ending.exit_status))
    ended_process = server.handle.process
    time_control = server.time_control
    game_session = server.login(IMPLEMENTOR.name)

    server.wait_for_own_shutdown(reboot=reboot)

    assert server.stopped and not server.crash_detected
    assert game_session.closed and server.sessions == []
    assert time_control.closed and server.time_control is None
    assert ended_process.stdin.closed, "the launcher released the server's input pipe"
    assert server.monitor.check_after_stop() == [], "the fixture's check after the test finds nothing"

    monkeypatch.setattr(conftest, "start_on_a_free_port", lambda *_arguments, **_keywords: "new handle")
    server.restart()
    assert server.handle == "new handle" and not server.stopped


@pytest.mark.parametrize(
    ("reboot", "log_text", "status", "problem"),
    [
        (False, logged(REBOOT_ENDING.final_message), 52, "status 52"),
        (True, logged(SHUTDOWN_ENDING.final_message), 0, "status 0"),
        (False, logged("Closing all sockets."), 0, "without logging 'Normal termination of game.'"),
        (True, logged("Closing all sockets."), 52, "without logging 'Rebooting.'"),
        (False, logged(SHUTDOWN_ENDING.final_message), 1, "status 1"),
        (False, "Error: signal 11\n" + logged(SHUTDOWN_ENDING.final_message), 0, "crash marker"),
        (False, logged("SYSERR: lost a file") + logged(SHUTDOWN_ENDING.final_message), 0, "lost a file"),
    ],
)
def test_an_own_shutdown_that_ends_wrongly_fails_the_test(
    fake_servers: FakeServers, reboot: bool, log_text: str, status: int, problem: str
) -> None:
    server = fake_servers.start(FAKE_SERVER_PROGRAM, log_text, str(status))
    with pytest.raises(pytest.fail.Exception, match=problem):
        server.wait_for_own_shutdown(reboot=reboot)

    assert server.crash_detected
    assert server.stopped


def test_a_server_that_does_not_end_by_itself_is_stopped_and_fails_the_test(
    monkeypatch: pytest.MonkeyPatch, fake_servers: FakeServers
) -> None:
    monkeypatch.setattr(conftest, "OWN_SHUTDOWN_TIMEOUT_SECONDS", 0.2)
    server = fake_servers.start(WAITING_SERVER_PROGRAM)
    with pytest.raises(pytest.fail.Exception, match="did not end by itself within 0.2s"):
        server.wait_for_own_shutdown()

    assert not server.handle.is_alive()
    assert server.crash_detected


def test_waiting_for_the_own_shutdown_of_a_stopped_server_fails_the_test() -> None:
    server = harness_server(None, None, launcher=StoppingLauncher())
    server.stop()
    with pytest.raises(pytest.fail.Exception, match="needs a running server"):
        server.wait_for_own_shutdown()
