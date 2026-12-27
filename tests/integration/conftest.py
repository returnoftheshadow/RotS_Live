"""Fixtures that give each scenario a fresh server built from the characters its marker declares."""

from __future__ import annotations

import os
import platform
import shutil
import sys
import uuid
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Optional, Sequence

import pytest

# Before any rots_harness import, so a failing assert in a shared helper reports its operands as a
# scenario's own asserts do. Lists the helper modules that use assert (unit/test_assert_rewrite.py).
pytest.register_assert_rewrite(
    "rots_harness.accounts",
    "rots_harness.immortal_commands",
    "rots_harness.inn",
    "rots_harness.saved_files",
    "rots_harness.shaping",
    "rots_harness.stat_reading",
    "rots_harness.text_lines",
)

from rots_harness import durations, groups, interrupts
from rots_harness.characters import CharacterSet
from rots_harness.world_resets import MobReset, ObjectReset, WorldReset
from rots_harness.crashmonitor import (
    REBOOT_ENDING,
    SHUTDOWN_ENDING,
    CrashMonitor,
    ExpectedSyserrs,
    expected_syserr_fragments,
)
from rots_harness.dockerlock import DEFAULT_LOCK_DIR, DEFAULT_WAIT_SECONDS, DockerLock, parse_wait_seconds
from rots_harness.launcher import (
    GAME_LOG_NAME,
    HARNESS_BINARY_RELATIVE,
    DockerComposeLauncher,
    LocalProcessLauncher,
    ServerHandle,
    ServerLauncher,
    check_repo_relative,
    set_aside_logs,
    start_on_a_free_port,
)
from rots_harness.libbuilder import (
    ROTSTOOL_RELATIVE,
    LibTemplateBuilder,
    RunLibProvider,
    discard_session_templates,
    session_templates_dir,
)
from rots_harness.replies import SETTLE_SECONDS
from rots_harness.retention import RunDirectoryReport, keep_run_directory
from rots_harness.session import GameSession, end_sessions
from rots_harness.sharding import SHARD_DURATIONS_RELATIVE, Shard, in_shard, parse_shard
from rots_harness.telnet_profile import SILENT_CLIENT, TelnetClientProfile
from rots_harness.timecontrol import (
    OUTPUT_LOG_NAME,
    REAL_TIME_SCHEDULE,
    TimeControl,
    parse_hour_timeout,
    server_schedule,
)

# tests/integration: this file, pytest.ini, the group files and the test world.
INTEGRATION_ROOT = Path(__file__).resolve().parent
# One <group>.txt per scenario group, holding its description; each registers a marker.
GROUPS_DIR = INTEGRATION_ROOT / groups.GROUPS_DIRECTORY_NAME
# The checkout whose bin/ and lib/ the harness uses; containers mount it at /rots.
REPO_ROOT = INTEGRATION_ROOT.parents[1]
# One directory per test: its lib, game.log and one transcript per character.
RUNS_ROOT = REPO_ROOT / "build" / "integration" / "runs"
# One folder per session, holding a template lib per character set that the session's workers share.
TEMPLATES_ROOT = REPO_ROOT / "build" / "integration" / "libs"
# The seed rotstool and every server use unless ROTS_IT_SEED gives another.
DEFAULT_SEED = 20261011
# The server binary when ROTS_IT_BINARY is unset.
DEFAULT_BINARY_RELATIVE = "bin/ageland"
# Names the test that used a run directory; written when the directory is made. The hyphen keeps
# it apart from the transcripts, which are named after characters, whose names are letters only.
TEST_NAME_FILE = "test-id.txt"
# Where pytest_configure keeps the function that puts back the signal handlers it replaced.
RESTORE_SIGNAL_HANDLERS_KEY = pytest.StashKey[Callable[[], None]]()
# Seconds added to every advance_hours wait for the reply to travel.
HOUR_TIMEOUT_MARGIN_SECONDS = 10.0
# Seconds the server fixture waits for a harness server's ready line once its login prompt has
# arrived.
READY_TIMEOUT_SECONDS = 30.0
# Seconds wait_for_own_shutdown gives a server to save everyone and end after `shutdown`.
OWN_SHUTDOWN_TIMEOUT_SECONDS = 30.0


# Where pytest_configure keeps the run's RunDirectoryReport.
RUN_DIRECTORY_REPORT_KEY = pytest.StashKey[RunDirectoryReport]()
# Set by pytest_collection_modifyitems when ROTS_IT_SHARD left this run's share empty although the
# selection was not; pytest_sessionfinish then reports success instead of "no tests ran".
SHARD_LEFT_NOTHING_KEY = pytest.StashKey[bool]()
# The workeroutput entry carrying SHARD_LEFT_NOTHING_KEY from a pytest-xdist worker to the
# controller, which collects no tests itself under pytest-xdist.
SHARD_LEFT_NOTHING_WORKER_OUTPUT = "rots_it_shard_left_nothing"
# Where pytest_configure keeps the session id naming this session's folder under TEMPLATES_ROOT;
# the controller makes it and each pytest-xdist worker receives the controller's.
SESSION_ID_KEY = pytest.StashKey[str]()
# The workerinput entry carrying the session id from the controller to a pytest-xdist worker.
SESSION_ID_WORKER_INPUT = "rots_it_session_id"
# The workeroutput entry carrying a pytest-xdist worker's kept run directories to the controller.
KEPT_RUN_DIRECTORIES_WORKER_OUTPUT = "rots_it_kept_run_directories"
# Where the controller keeps every pytest-xdist worker it starts, so pytest_sessionfinish can list
# each worker's kept run directories.
WORKER_NODES_KEY = pytest.StashKey[list]()
# Where the controller keeps the Docker lock it holds while the tests run; absent while it holds
# none.
DOCKER_LOCK_KEY = pytest.StashKey[DockerLock]()
# Each test's last recorded time, which the run plan estimates a run from.
DURATIONS_FILE = REPO_ROOT / durations.DURATIONS_RELATIVE
# Each test's committed time from CI, which ROTS_IT_SHARD balances the shards by.
SHARD_DURATIONS_FILE = INTEGRATION_ROOT / SHARD_DURATIONS_RELATIVE
# The name the subgroup marking check is registered under as a plugin.
SUBGROUP_CHECK_PLUGIN_NAME = "rots_it_subgroup_marking_check"


@pytest.hookimpl(trylast=True)
def pytest_configure(config: pytest.Config) -> None:
    """Register a marker per group and subgroup file and the subgroup marking check.

    Then stop the run with a usage error for a bad group file, an unregistered marker in -m or a bad
    ROTS_IT_* variable.

    Runs after the built-in plugins have registered their markers, so -m may name them. When
    the checks pass, makes SIGTERM and SIGHUP interrupt the run like Ctrl-C, so the Docker lock
    is released and every started server stopped, starts the kept run directory report, and
    sets the session id: a new one in the controller, the controller's in a pytest-xdist worker.
    The controller also starts recording each test's time.
    """
    subgroups = register_group_markers(config)
    config.pluginmanager.register(SubgroupMarkingCheck(subgroups), SUBGROUP_CHECK_PLUGIN_NAME)
    expression = config.getoption("markexpr", default="") or ""
    registered = groups.registered_marker_names(config.getini("markers"))
    unknown = groups.unknown_marker_names(expression, registered)
    if unknown:
        raise pytest.UsageError(
            f"unknown group or marker {', '.join(unknown)} in -m {expression!r}; registered: {', '.join(registered)}"
        )
    validate_environment()
    config.stash[RESTORE_SIGNAL_HANDLERS_KEY] = interrupts.install_interrupt_handlers()
    report = RunDirectoryReport()
    config.pluginmanager.register(report)
    config.stash[RUN_DIRECTORY_REPORT_KEY] = report
    if is_worker(config):
        config.stash[SESSION_ID_KEY] = config.workerinput[SESSION_ID_WORKER_INPUT]
    else:
        config.stash[SESSION_ID_KEY] = uuid.uuid4().hex[:12]
        config.stash[WORKER_NODES_KEY] = []
        config.pluginmanager.register(durations.DurationRecorder(DURATIONS_FILE))


def is_worker(config: pytest.Config) -> bool:
    """Return whether this process is a pytest-xdist worker.

    The process the run started in is the controller, with or without workers.
    """
    return hasattr(config, "workerinput")


@pytest.hookimpl(optionalhook=True)
def pytest_configure_node(node) -> None:
    """Give a pytest-xdist worker the controller's session id, and keep the worker.

    The worker is kept so its kept run directories are listed.
    """
    node.workerinput[SESSION_ID_WORKER_INPUT] = node.config.stash[SESSION_ID_KEY]
    node.config.stash[WORKER_NODES_KEY].append(node)


def register_group_markers(config: pytest.Config) -> dict[str, list[str]]:
    """Register each group and subgroup file's marker, and return each group's subgroups.

    Registering lets --strict-markers and -m accept the group. The return gives each group that has
    subgroups, with them (groups.subgroups_by_parent).

    Raises pytest.UsageError for a group file the harness cannot read, or one named like a
    marker pytest.ini or pytest itself already registers.
    """
    try:
        group_list = groups.read_groups(GROUPS_DIR)
    except (groups.GroupFileError, OSError) as error:
        raise pytest.UsageError(f"cannot read the scenario groups: {error}") from error
    registered = set(groups.registered_marker_names(config.getini("markers")))
    for group in group_list:
        if group.name in registered:
            raise pytest.UsageError(
                f"the group file for {group.name} in {GROUPS_DIR} names "
                f"the marker {group.name}, which is already registered"
            )
        config.addinivalue_line("markers", f"{group.name}: {group.description}")
    return groups.subgroups_by_parent(group_list)


class SubgroupMarkingCheck:
    """Stops the run when a collected test breaks the subgroup marking rules.

    groups.subgroup_marking_problems states the rules.
    """

    def __init__(self, subgroups: dict[str, list[str]]) -> None:
        # Each group that has subgroups, with them, as the group files register them.
        self._subgroups = subgroups

    @pytest.hookimpl(tryfirst=True)
    def pytest_collection_modifyitems(self, session: pytest.Session, items: list[pytest.Item]) -> None:
        """Raise pytest.UsageError naming each collected test that breaks the rules.

        Each test is named with what is wrong.

        tryfirst, so neither -m and -k nor the shard (this file's pytest_collection_modifyitems) has
        deselected anything yet: every collected test is checked, whatever the run selects.
        """
        tests = ((item.nodeid, {marker.name for marker in item.iter_markers()}) for item in items)
        problems = groups.subgroup_marking_problems(tests, self._subgroups)
        if problems:
            message = "scenarios break the subgroup marking rules:\n" + "\n".join(problems)
            # A pytest-xdist worker hands shouldstop to the controller, which stops the run with
            # this message; without it the controller reports only a crashed worker.
            session.shouldstop = message
            raise pytest.UsageError(message)


def pytest_unconfigure(config: pytest.Config) -> None:
    """Put back the signal handlers pytest_configure replaced.

    In the controller, prints the kept run directories to stderr when no terminal summary listed
    them; a pytest-xdist worker never prints them, since the controller lists them.
    """
    restore_signal_handlers = config.stash.get(RESTORE_SIGNAL_HANDLERS_KEY, None)
    if restore_signal_handlers is not None:
        restore_signal_handlers()
    if is_worker(config):
        return
    report = config.stash.get(RUN_DIRECTORY_REPORT_KEY, None)
    if report is not None and report.kept and config.pluginmanager.get_plugin("terminalreporter") is None:
        print("kept run directories:", *report.summary_lines(), sep="\n", file=sys.stderr, flush=True)


def validate_environment() -> None:
    """Raise pytest.UsageError naming the first ROTS_IT_* variable whose value is unusable."""
    launcher_mode()
    session_seed()
    lock_wait_seconds()
    binary_relative()
    hour_timeout_seconds()
    shard()


@pytest.hookimpl(trylast=True)
def pytest_collection_modifyitems(config: pytest.Config, items: list[pytest.Item]) -> None:
    """Keep only this run's share of the selected tests when ROTS_IT_SHARD is set.

    The rest are deselected.

    trylast, so the -m and -k deselection has already run and the shards split only the selection.
    The shares are balanced by SHARD_DURATIONS_FILE (sharding.in_shard).
    """
    selected_shard = shard()
    if selected_shard is None or not items:
        return
    kept_ids = in_shard((item.nodeid for item in items), selected_shard, durations.read_durations(SHARD_DURATIONS_FILE))
    kept = [item for item in items if item.nodeid in kept_ids]
    deselected = [item for item in items if item.nodeid not in kept_ids]
    if deselected:
        config.hook.pytest_deselected(items=deselected)
        items[:] = kept
    config.stash[SHARD_LEFT_NOTHING_KEY] = not kept


@pytest.hookimpl(hookwrapper=True)
def pytest_runtestloop(session: pytest.Session):
    """Take the Docker lock in the controller before any test runs.

    It does so only when controller_needs_docker_lock says so.

    pytest_sessionfinish releases it. Stops the run before any test when the lock cannot be taken.
    """
    if not is_worker(session.config) and controller_needs_docker_lock(session):
        take_docker_lock(session.config)
    yield


def controller_needs_docker_lock(session: pytest.Session) -> bool:
    """Return whether the controller holds the Docker lock while the tests run.

    It does only for the Docker launcher, and never for --collect-only.

    It is needed when the run may start a server: always when pytest-xdist workers run the
    tests, since the controller then collects none, and otherwise when a selected test uses the
    server fixture. A missing or stale server, harness server or rotstool takes no lock, so each
    scenario fails at once with the build command instead of after the lock wait. The harness
    server is checked whenever workers run the tests, since the controller cannot see which of
    them need it.
    """
    config = session.config
    if launcher_mode() != "docker" or config.option.collectonly:
        return False
    distributed = config.pluginmanager.has_plugin("dsession")
    if not distributed and not any("server" in item.fixturenames for item in session.items):
        return False
    selected = selected_launcher()
    try:
        selected.require_program(binary_relative())
        selected.require_program(ROTSTOOL_RELATIVE)
        if distributed or needs_harness_binary(session.items):
            selected.require_program(HARNESS_BINARY_RELATIVE)
    except RuntimeError:
        return False
    return True


def needs_harness_binary(items: Sequence[pytest.Item]) -> bool:
    """Return whether any of items runs its server on the harness binary.

    An item does when it uses the server fixture without @pytest.mark.real_login.
    """
    return any("server" in item.fixturenames and item.get_closest_marker("real_login") is None for item in items)


def take_docker_lock(config: pytest.Config) -> None:
    """Take the Docker lock on this checkout's build tree and keep it in the stash.

    pytest_sessionfinish releases it from there.

    Waits up to ROTS_IT_LOCK_WAIT while another job holds the tree, then stops the run with
    pytest.exit, as it does at once when the lock directory is missing.
    """
    lock_dir = Path(os.environ.get("ROTS_IT_DOCKER_LOCK_DIR", str(DEFAULT_LOCK_DIR)))
    lock = DockerLock(lock_dir, REPO_ROOT, wait_seconds=lock_wait_seconds(), report=terminal_line_writer(config))
    try:
        lock.acquire(purpose="integration test session")
    except RuntimeError as failure:
        pytest.exit(
            f"cannot take the Docker lock: {type(failure).__name__}: {failure}", returncode=pytest.ExitCode.INTERRUPTED
        )
    config.stash[DOCKER_LOCK_KEY] = lock


@pytest.hookimpl(trylast=True)
def pytest_sessionfinish(session: pytest.Session, exitstatus: int) -> None:
    """Turn "no tests ran" into success for a shard with an empty share of a non-empty selection.

    This holds with or without pytest-xdist workers. Then end this process's part of the session.

    A pytest-xdist worker hands its kept run directories, and whether the shard left it nothing, to
    the controller. The controller adds every worker's run directories to its own report, releases
    the Docker lock, and deletes the session's templates unless ROTS_IT_KEEP=1.
    """
    # trylast: pytest's own pytest_sessionfinish tears down the fixtures an interrupt left set up,
    # stopping their servers, and pytest-xdist's stops the workers; both run first.
    config = session.config
    shard_left_nothing = config.stash.get(SHARD_LEFT_NOTHING_KEY, False)
    report = config.stash[RUN_DIRECTORY_REPORT_KEY]
    if is_worker(config):
        config.workeroutput[KEPT_RUN_DIRECTORIES_WORKER_OUTPUT] = report.worker_entries()
        config.workeroutput[SHARD_LEFT_NOTHING_WORKER_OUTPUT] = shard_left_nothing
        return
    for node in config.stash[WORKER_NODES_KEY]:
        # Read from every worker started rather than as each one stops: an interrupt ends the
        # controller's event loop before it hears from the workers still stopping their servers.
        # A worker that died without finishing its session has no workeroutput.
        worker_output = getattr(node, "workeroutput", {})
        report.merge_worker_entries(worker_output.get(KEPT_RUN_DIRECTORIES_WORKER_OUTPUT, []))
        # Every worker collects and shards the same selection, so any one of them speaks for all.
        shard_left_nothing = shard_left_nothing or bool(worker_output.get(SHARD_LEFT_NOTHING_WORKER_OUTPUT, False))
    if exitstatus == pytest.ExitCode.NO_TESTS_COLLECTED and shard_left_nothing:
        session.exitstatus = pytest.ExitCode.OK
    lock = config.stash.get(DOCKER_LOCK_KEY, None)
    if lock is not None:
        lock.release()
    if not keep_requested():
        discard_session_templates(TEMPLATES_ROOT, config.stash[SESSION_ID_KEY])


def terminal_line_writer(config: pytest.Config) -> Callable[[str], None]:
    """Return a function that writes one line to the terminal at once.

    It writes even while pytest captures output.

    Falls back to stderr when the capture or terminal plugin is absent (for example under -p
    no:terminal).
    """
    capture_manager = config.pluginmanager.get_plugin("capturemanager")
    terminal_reporter = config.pluginmanager.get_plugin("terminalreporter")
    if capture_manager is None or terminal_reporter is None:
        return lambda message: print(message, file=sys.stderr, flush=True)

    def write_line(message: str) -> None:
        with capture_manager.global_and_fixture_disabled():
            terminal_reporter.write_line(message)
            # Piped or redirected output is block-buffered; without the flush the line waits there.
            terminal_reporter.flush()

    return write_line


def launcher_mode() -> str:
    """Return 'local' or 'docker' from ROTS_IT_LAUNCHER.

    It defaults to local on Linux and Docker elsewhere.
    """
    mode = os.environ.get("ROTS_IT_LAUNCHER") or ("local" if platform.system() == "Linux" else "docker")
    if mode not in ("local", "docker"):
        raise pytest.UsageError(f"ROTS_IT_LAUNCHER must be 'local' or 'docker', not {mode!r}")
    return mode


def keep_requested() -> bool:
    """Return whether ROTS_IT_KEEP=1 asks to keep every run directory and template."""
    return os.environ.get("ROTS_IT_KEEP") == "1"


def session_seed() -> int:
    """Return the random seed for rotstool and every server, from ROTS_IT_SEED or the default.

    Raise pytest.UsageError.
    """
    value = os.environ.get("ROTS_IT_SEED")
    if value is None:
        return DEFAULT_SEED
    try:
        return int(value)
    except ValueError:
        raise pytest.UsageError(f"ROTS_IT_SEED must be an integer, not {value!r}") from None


def shard() -> Optional[Shard]:
    """Return the share of the selected tests ROTS_IT_SHARD (k/N) asks this run to keep.

    None runs them all. Raises pytest.UsageError.
    """
    value = os.environ.get("ROTS_IT_SHARD")
    if value is None:
        return None
    try:
        return parse_shard(value)
    except ValueError:
        raise pytest.UsageError(
            f"ROTS_IT_SHARD must be k/N with whole numbers and 1 <= k <= N, such as 2/4, not {value!r}"
        ) from None


def lock_wait_seconds() -> float:
    """Return the seconds to wait for the Docker lock, from ROTS_IT_LOCK_WAIT or the default.

    Raises pytest.UsageError.
    """
    value = os.environ.get("ROTS_IT_LOCK_WAIT")
    if value is None:
        return DEFAULT_WAIT_SECONDS
    try:
        return parse_wait_seconds(value)
    except ValueError:
        raise pytest.UsageError(
            f"ROTS_IT_LOCK_WAIT must be a finite number of seconds of at least 0, not {value!r}"
        ) from None


def binary_relative() -> str:
    """Return the server binary from ROTS_IT_BINARY or the default.

    Raise pytest.UsageError unless it names a path below the repo root.
    """
    value = os.environ.get("ROTS_IT_BINARY", DEFAULT_BINARY_RELATIVE)
    try:
        check_repo_relative(value)
    except ValueError:
        raise pytest.UsageError(
            f"ROTS_IT_BINARY must name a file relative to the repository root and inside it, not {value!r}"
        ) from None
    return value


def hour_timeout_seconds() -> float:
    """Return the seconds advance_hours allows per game hour.

    The value is ROTS_IT_HOUR_TIMEOUT's, or the default.

    Raises pytest.UsageError.
    """
    value = os.environ.get("ROTS_IT_HOUR_TIMEOUT")
    try:
        return parse_hour_timeout(value)
    except ValueError:
        raise pytest.UsageError(
            f"ROTS_IT_HOUR_TIMEOUT must be a positive, finite number of seconds, not {value!r}"
        ) from None


@dataclass
class HarnessServer:
    """One test's running server, its lib and run directory, and the sessions opened to it."""

    # The running server; restart() replaces it, and the server fixture stops it after the test.
    handle: ServerHandle
    # This test's own copy of the character set's template lib.
    lib_dir: Path
    # Holds the lib, game.log and one transcript per character.
    run_dir: Path
    # The characters the test's marker declared; login() looks names up here.
    character_set: CharacterSet
    # Reads the server's log and exit state for crash evidence.
    monitor: CrashMonitor
    # Stops the old server and starts the new one in restart().
    launcher: ServerLauncher
    # The random seed every server of the test is started with.
    seed: int
    # Every session connect() or login() opened; the server fixture quits those that logged in
    # and closes the rest after the test.
    sessions: list[GameSession] = field(default_factory=list)
    # Set by the crash checks; keeps the run directory.
    crash_detected: bool = False
    # What the crash check found during an interrupted run, listed under the kept run directory
    # instead of failing the test.
    interrupted_problems: list[str] = field(default_factory=list)
    # Reads a harness server's replies and drives its game time; None for plain bin/ageland.
    time_control: Optional[TimeControl] = None
    # The harness server's schedule, which restart() starts the new server with; None for plain
    # bin/ageland.
    schedule: str | None = None
    # The harness server's entry token, which login() enters with and restart() replaces; None for
    # plain bin/ageland, whose characters log in through the account menu.
    entry_token: str | None = None
    # How many servers the test has booted: 1, and one more for each restart().
    boots: int = 1
    # Whether the server was stopped or ended by itself, and restart() has not booted another.
    stopped: bool = False
    # The SYSERRs the test's @pytest.mark.expect_syserr(...) names.
    expected_syserrs: ExpectedSyserrs = field(default_factory=ExpectedSyserrs)

    def connect(self, name: str, client: TelnetClientProfile = SILENT_CLIENT) -> GameSession:
        """Open a session for the named declared character, answering negotiation as client.

        The session does not log in. It is registered at once, so the fixture closes it after the
        test if it never logs in.
        """
        character = self.character_set.character(name)
        game_session = GameSession(
            self.handle,
            character.name,
            self.character_set.email,
            self.character_set.password,
            self.run_dir,
            client=client,
            entry_token=self.entry_token,
        )
        self.sessions.append(game_session)
        return game_session

    def login(self, name: str, client: TelnetClientProfile = SILENT_CLIENT) -> GameSession:
        """Log the named character in as client and return its session.

        The fixture quits it at teardown.
        """
        game_session = self.connect(name, client)
        try:
            game_session.login()
        except BaseException:
            # Closed here so the failure does not leave a socket open; it stays registered, and
            # teardown skips closed sessions, so it is neither quit nor closed twice.
            game_session.close()
            raise
        return game_session

    def advance_hours(self, hours: int) -> None:
        """Run hours game hours on a harness server and return once the server acknowledges them.

        Fails the test when the test has no @pytest.mark.schedule(...): neither plain bin/ageland
        nor the real-time schedule takes time requests.
        """
        if self.time_control is None or self.schedule == REAL_TIME_SCHEDULE:
            pytest.fail("advance_hours needs @pytest.mark.schedule(...) on the test", pytrace=False)
        self.time_control.advance_hours(hours, hours * hour_timeout_seconds() + HOUR_TIMEOUT_MARGIN_SECONDS)

    def text_after_hours(
        self,
        session: GameSession,
        hours: int = 1,
        expected_marker: str | None = None,
        *,
        settle: float = SETTLE_SECONDS,
    ) -> str:
        """Advance hours game hours and return what session reads through settle seconds after.

        The text includes what was unread before the call. With expected_marker, reads up to it
        first, failing with SessionTimeout when it does not arrive within expect's default timeout.
        Nothing else is checked.
        """
        self.advance_hours(hours)
        # advance_hours returns once the server has run the hours, so the drain collects their text.
        if expected_marker is not None:
            heard = session.expect([expected_marker])
            settled = session.drain(settle)
            return heard + settled

        return session.drain(settle)

    def relog(self, session: GameSession) -> GameSession:
        """Quit session's character, log it in again with login, and return the new session.

        The new session answers negotiation as the old one's client did. The old session is
        closed; the new one is quit at teardown like any other login. Callers rebind their name to
        the new session. QuitRefused and LoginRefused pass through.
        """
        session.quit()
        return self.login(session.character_name, session.client)

    def stop(self) -> None:
        """Stop the server with every session still logged in, as a service stop does.

        The sessions are closed rather than quit, so whatever the characters hold is saved by the
        stop. The stop is checked as the fixture checks its stop after the test, and a problem
        fails the test here. The lib is then the test's to change until restart(), and a test may
        end without one. Does nothing when the server is already stopped.
        """
        if self.stopped:
            return

        self._clean_up_and_check(self.monitor.check_after_stop)

    def wait_for_own_shutdown(self, *, reboot: bool = False) -> None:
        """Wait for the server to end by itself after a character typed `shutdown`.

        With reboot, the command was `shutdown reboot`. Leaves everything as stop() does: the
        sessions are closed, never quit, and only after the server has ended; the lib is the
        test's to change until restart(), and the test may end without one.

        Fails the test when the server is already stopped, has not ended within
        OWN_SHUTDOWN_TIMEOUT_SECONDS (it is then stopped), logs a crash marker or an unexpected
        SYSERR, or ends without the final log message and exit status that belong to the command,
        so a crash is never taken for the requested shutdown.
        """
        if self.stopped:
            pytest.fail("wait_for_own_shutdown needs a running server, and this one is stopped", pytrace=False)

        ending = REBOOT_ENDING if reboot else SHUTDOWN_ENDING
        early_problems = []
        if not self.handle.wait_for_exit(OWN_SHUTDOWN_TIMEOUT_SECONDS):
            early_problems.append(f"the server did not end by itself within {OWN_SHUTDOWN_TIMEOUT_SECONDS}s")
        self._clean_up_and_check(lambda: self.monitor.check_after_own_shutdown(ending), early_problems)

    def _clean_up_and_check(self, check: Callable[[], list[str]], early_problems: Sequence[str] = ()) -> None:
        """Stop the server if it still runs, release what the test held of it, and run check.

        Fails the test with early_problems and what check returns, if there are any.
        """
        # On a server that has ended this only removes its container and closes its stdin pipe.
        self.launcher.stop(self.handle)
        self.stopped = True
        for game_session in self.sessions:
            game_session.close()
        self.sessions.clear()
        if self.time_control is not None:
            self.time_control.close()
            self.time_control = None
        problems = [*early_problems, *check()]
        if problems:
            self.crash_detected = True
            pytest.fail("problems while stopping the server:\n" + "\n".join(problems))

    def restart(self) -> None:
        """Stop the server as stop() does, unless it is stopped, and boot a new one on the same lib.

        The stopped server's logs are kept beside the new server's as game.boot-<n>.log (and
        stdout.boot-<n>.log). Characters log in again with login(), which reaches the new server.
        """
        self.stop()
        set_aside_logs(self.run_dir, self.boots, (GAME_LOG_NAME, OUTPUT_LOG_NAME))
        self.boots += 1
        self.handle = start_on_a_free_port(self.launcher, self.run_dir, self.lib_dir, self.seed, schedule=self.schedule)
        self.stopped = False
        self.monitor = CrashMonitor(self.handle, expected=self.expected_syserrs)
        if self.schedule is not None:
            self.time_control, self.entry_token = start_time_control(
                self.launcher, self.handle, self.schedule, self.run_dir
            )


def start_time_control(
    server_launcher: ServerLauncher, handle: ServerHandle, schedule: str, run_dir: Path
) -> tuple[TimeControl, str]:
    """Return the TimeControl of a harness server started with schedule, and its entry token.

    They are returned once the server has written its ready line, which carries the token.

    Any failure, including the constructor's OSError for an output log it cannot open, stops the
    server.
    """
    time_control = None
    try:
        time_control = TimeControl(handle.process.stdin, handle.process.stdout, run_dir / OUTPUT_LOG_NAME)
        entry_token = time_control.wait_ready(schedule, READY_TIMEOUT_SECONDS)
    except BaseException:
        server_launcher.stop(handle)
        if time_control is not None:
            time_control.close()
        raise
    return time_control, entry_token


def selected_launcher() -> ServerLauncher:
    """Return the launcher ROTS_IT_LAUNCHER selects, running ROTS_IT_BINARY (default bin/ageland).

    It checks no program.
    """
    if launcher_mode() == "local":
        return LocalProcessLauncher(REPO_ROOT, binary_relative())
    return DockerComposeLauncher(REPO_ROOT, binary_relative())


@pytest.fixture(scope="session")
def harness_launcher(request: pytest.FixtureRequest) -> ServerLauncher:
    """Return the launcher selected_launcher returns.

    Raises RuntimeError with that launcher's build command when the server or rotstool is missing,
    or older than the sources it is built from (ServerLauncher.require_program), and likewise for
    the harness server when a selected test needs it (needs_harness_binary).
    """
    selected = selected_launcher()
    selected.require_program(binary_relative())
    selected.require_program(ROTSTOOL_RELATIVE)
    if needs_harness_binary(request.session.items):
        selected.require_program(HARNESS_BINARY_RELATIVE)
    return selected


@pytest.fixture(scope="session")
def lib_provider(pytestconfig: pytest.Config, harness_launcher: ServerLauncher) -> RunLibProvider:
    """Build each character set's template at most once in the session's template folder.

    Every worker shares that folder.

    The controller deletes the folder at the end of the session unless ROTS_IT_KEEP=1.
    """
    builder = LibTemplateBuilder(REPO_ROOT, INTEGRATION_ROOT / "world", harness_launcher)
    return RunLibProvider(
        builder, session_templates_dir(TEMPLATES_ROOT, pytestconfig.stash[SESSION_ID_KEY]), session_seed()
    )


def character_set_for(request: pytest.FixtureRequest) -> CharacterSet:
    """Return the characters the test's @pytest.mark.characters(...) declares.

    Fail the test when it has none.
    """
    marker = request.node.get_closest_marker("characters")
    if marker is None or not marker.args:
        pytest.fail(
            f"{request.node.nodeid} uses the server fixture without @pytest.mark.characters(...)", pytrace=False
        )
    return CharacterSet(tuple(marker.args))


def world_resets_for(request: pytest.FixtureRequest) -> tuple[WorldReset, ...]:
    """Return the mobs and objects the test's @pytest.mark.world_resets(...) places at boot.

    None without the marker. Fails the test when an argument is not a MobReset or ObjectReset.
    """
    marker = request.node.get_closest_marker("world_resets")
    if marker is None:
        return ()
    for argument in marker.args:
        if not isinstance(argument, (MobReset, ObjectReset)):
            pytest.fail(
                f"{request.node.nodeid}: world_resets takes MobReset and ObjectReset values, not {argument!r}",
                pytrace=False,
            )
    return tuple(marker.args)


def expected_syserrs_for(request: pytest.FixtureRequest) -> ExpectedSyserrs:
    """Return the SYSERRs the test's @pytest.mark.expect_syserr(...) markers name, none without one.

    Fail the test on a malformed marker.
    """
    try:
        fragments = expected_syserr_fragments(marker.args for marker in request.node.iter_markers("expect_syserr"))
    except ValueError as malformed:
        pytest.fail(f"{request.node.nodeid}: {malformed}", pytrace=False)
    return ExpectedSyserrs(fragments)


def schedule_for(request: pytest.FixtureRequest) -> Optional[str]:
    """Return the schedule the test's server runs, or None for plain bin/ageland.

    timecontrol.server_schedule decides it from the markers. Fail the test on a malformed or
    conflicting marker.
    """
    marker = request.node.get_closest_marker("schedule")
    schedule_args = None if marker is None else marker.args
    real_login = request.node.get_closest_marker("real_login") is not None
    try:
        return server_schedule(schedule_args, real_login)
    except ValueError as malformed:
        pytest.fail(f"{request.node.nodeid}: {malformed}", pytrace=False)


@pytest.fixture
def server(request: pytest.FixtureRequest, harness_launcher: ServerLauncher, lib_provider: RunLibProvider):
    """Yield a fresh HarnessServer on a lib holding the test's declared characters and world resets.

    After the test it quits every session, stops the server, and fails the test when a session
    does not quit, the shutdown shows problems, or a fragment the test's
    @pytest.mark.expect_syserr(...) names matched no SYSERR line of any server the test booted;
    during an interrupted run those problems are listed under the kept run directory instead.
    The run directory, whose test-id.txt names the test, is deleted unless the lib or server
    failed to set up after the lib was copied, any test in the session has failed, this server's
    checks failed, the run was interrupted, or ROTS_IT_KEEP=1. Kept directories are listed at the
    end of the run. A test marked @pytest.mark.schedule(name) gets the harness binary with that
    schedule, whose time advance_hours drives; a test marked @pytest.mark.real_login gets plain
    bin/ageland; any other test gets the harness binary with the real-time schedule. On the
    harness binary, login() enters characters with the server's entry token instead of the
    account menu.
    """
    report = request.config.stash[RUN_DIRECTORY_REPORT_KEY]
    character_set = character_set_for(request)
    resets = world_resets_for(request)
    schedule = schedule_for(request)
    expected_syserrs = expected_syserrs_for(request)
    if schedule is not None:
        harness_launcher.require_program(HARNESS_BINARY_RELATIVE)
    run_dir = RUNS_ROOT / uuid.uuid4().hex[:12]
    run_dir.mkdir(parents=True)
    (run_dir / TEST_NAME_FILE).write_text(request.node.nodeid + "\n", encoding="utf-8")
    try:
        lib_dir = lib_provider.lib_for(character_set, run_dir, resets)
        seed = session_seed()
        handle = start_on_a_free_port(harness_launcher, run_dir, lib_dir, seed, schedule=schedule)
        time_control = None
        entry_token = None
        if schedule is not None:
            time_control, entry_token = start_time_control(harness_launcher, handle, schedule, run_dir)
    except BaseException:
        # BaseException so an interrupted setup keeps its evidence too. keep_run_directory never
        # sees this case: a run directory holding more than test-id.txt is always kept, because its
        # game.log and lib are the only evidence of why the server did not start. A failure
        # before the lib was copied (a rotstool refusal) leaves nothing else in it.
        if any(entry.name != TEST_NAME_FILE for entry in run_dir.iterdir()):
            report.record_kept(run_dir, request.node.nodeid)
        else:
            shutil.rmtree(run_dir, ignore_errors=True)
        raise
    monitor = CrashMonitor(handle, expected=expected_syserrs)
    harness_server = HarnessServer(
        handle,
        lib_dir,
        run_dir,
        character_set,
        monitor,
        harness_launcher,
        seed,
        time_control=time_control,
        schedule=schedule,
        entry_token=entry_token,
        expected_syserrs=expected_syserrs,
    )
    try:
        yield harness_server
    finally:
        interruption: KeyboardInterrupt | None = None
        teardown_problems: list[str] = []
        try:
            try:
                server_alive = harness_server.handle.is_alive()
                teardown_problems = end_sessions(harness_server.sessions, server_alive)
            finally:
                harness_launcher.stop(harness_server.handle)
        except KeyboardInterrupt as caught:
            # Ctrl-C, SIGTERM or SIGHUP while sessions quit or the server stops. Stopping again
            # finishes a stop the interrupt cut short; the interrupt is raised once the run
            # directory is recorded.
            interruption = caught
            harness_launcher.stop(harness_server.handle)
        if harness_server.time_control is not None:
            harness_server.time_control.close()
        # missing() comes last: only once the final stop's log lines are read is a fragment never
        # logged.
        problems = teardown_problems + harness_server.monitor.check_after_stop() + expected_syserrs.missing()
        interrupted = report.interrupted or interruption is not None
        keep = keep_run_directory(
            keep_requested(), request.session.testsfailed, harness_server.crash_detected or bool(problems), interrupted
        )
        if keep:
            notes = harness_server.interrupted_problems + problems if interrupted else []
            report.record_kept(run_dir, request.node.nodeid, notes)
        else:
            shutil.rmtree(run_dir, ignore_errors=True)
        if interruption is not None:
            raise interruption
        # An interrupt that reaches the server too ends it, so during one the problems are only
        # listed with the kept run directory and the run's exit status reports the interrupt.
        if problems and not interrupted:
            pytest.fail("problems while ending the test:\n" + "\n".join(problems))


@pytest.fixture(autouse=True)
def fail_on_server_crash(request: pytest.FixtureRequest):
    """Fail a test that uses the server fixture when the server shows crash evidence.

    Evidence shown by the end of the test counts.

    During an interrupted run the evidence is listed with the kept run directory instead.
    """
    # Requesting server here registers its finalizer first; finalizers run last in, first out,
    # so this check runs while the server is still up, before the server fixture quits sessions.
    harness_server = request.getfixturevalue("server") if "server" in request.fixturenames else None
    yield
    # stop() or wait_for_own_shutdown() has already checked a server the test left stopped, whose
    # exit is no crash.
    if harness_server is not None and not harness_server.stopped:
        problems = harness_server.monitor.check()
        if problems:
            harness_server.crash_detected = True
            if request.config.stash[RUN_DIRECTORY_REPORT_KEY].interrupted:
                harness_server.interrupted_problems.extend(problems)
            else:
                pytest.fail("server problems during this test:\n" + "\n".join(problems))
