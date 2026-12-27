from __future__ import annotations

from pathlib import Path

import pytest

from rots_harness import crashmonitor
from rots_harness.crashmonitor import (
    REBOOT_ENDING,
    SHUTDOWN_ENDING,
    CrashMonitor,
    ExpectedSyserrs,
    OwnShutdownEnding,
    expected_syserr_fragments,
)
from rots_harness.launcher import ServerHandle


class FakeProcess:
    """Stands in for a Popen: poll() reports a settable exit status."""

    def __init__(self, returncode: int | None = None) -> None:
        # The exit status poll() reports; None while the fake process is running.
        self.returncode = returncode

    def poll(self) -> int | None:
        return self.returncode


def make_handle(tmp_path: Path, returncode: int | None = None) -> ServerHandle:
    """Return a handle over an empty log file and a fake process with the given exit status."""
    log_path = tmp_path / "game.log"
    log_path.write_text("", encoding="latin-1")
    return ServerHandle("127.0.0.1", 1, log_path, FakeProcess(returncode))  # type: ignore[arg-type]


def append_log(handle: ServerHandle, text: str) -> None:
    """Append text to the handle's log."""
    with handle.log_path.open("a", encoding="latin-1") as log_file:
        log_file.write(text)


def test_clean_log_reports_nothing(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    handle.log_path.write_text("Sep 19 :: Boot db -- DONE.\n", encoding="latin-1")
    assert CrashMonitor(handle).check() == []


def test_the_default_list_allows_no_syserr() -> None:
    assert crashmonitor.DEFAULT_ALLOWED == ()


def test_harmless_boot_lines_are_not_problems(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    handle.log_path.write_text(
        "x :: file_to_string_read_lines: could not open ../log/lastdeath\n"
        "x :: Could not open /judp/password, disabling JUDP.\n"
        "x :: Error reading board: No such file or directory\n",
        encoding="latin-1",
    )
    assert CrashMonitor(handle).check() == []


def test_allowed_syserr_lines_are_ignored_but_others_are_reported(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    handle.log_path.write_text(
        "x :: SYSERR: tolerated fragment here\nx :: SYSERR: boot error - 0 records counted\n",
        encoding="latin-1",
    )
    problems = CrashMonitor(handle, allowed_syserr_fragments=("tolerated fragment",)).check()
    assert len(problems) == 1 and "0 records counted" in problems[0]


def test_object_refresh_syserr_is_reported_by_default(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    handle.log_path.write_text(
        "x :: SYSERR: failed to refresh account-native object file for Testmage: Permission denied\n",
        encoding="latin-1",
    )
    problems = CrashMonitor(handle).check()
    assert len(problems) == 1 and "Permission denied" in problems[0]


def test_sanitizer_report_and_process_exit_are_reported(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=-11)
    handle.log_path.write_text("==12==ERROR: AddressSanitizer: heap-use-after-free on address\n", encoding="latin-1")
    problems = CrashMonitor(handle).check()
    assert any("AddressSanitizer" in problem for problem in problems)
    assert any("exited" in problem for problem in problems)


def test_check_only_reports_new_lines(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    monitor = CrashMonitor(handle)
    handle.log_path.write_text("x :: SYSERR: first\n", encoding="latin-1")
    assert len(monitor.check()) == 1
    assert monitor.check() == []
    append_log(handle, "x :: SYSERR: second\n")
    assert len(monitor.check()) == 1


def test_missing_log_file_reports_nothing_until_the_process_exits(tmp_path: Path) -> None:
    process = FakeProcess()
    handle = ServerHandle("127.0.0.1", 1, tmp_path / "missing.log", process)  # type: ignore[arg-type]
    monitor = CrashMonitor(handle)
    assert monitor.check() == []

    process.returncode = 0
    problems = monitor.check()
    assert len(problems) == 1
    assert "exited" in problems[0]


def test_clean_shutdown_with_only_the_signal_notice_reports_nothing(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=0)
    append_log(handle, "Sep 24 :: Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...\n")
    assert CrashMonitor(handle).check_after_stop() == []


def test_sanitizer_report_written_during_shutdown_is_reported(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=0)
    append_log(
        handle,
        "Sep 24 :: Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...\n"
        "==12==ERROR: AddressSanitizer: heap-use-after-free on address\n",
    )
    problems = CrashMonitor(handle).check_after_stop()
    assert len(problems) == 1, problems
    assert problems[0].startswith("crash marker in log") and "AddressSanitizer" in problems[0], problems


def test_signal_death_after_stop_is_reported_with_its_status(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=137)
    problems = CrashMonitor(handle).check_after_stop()
    assert len(problems) == 1, problems
    assert "137" in problems[0], problems


def test_process_still_running_after_stop_is_reported(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=None)
    problems = CrashMonitor(handle).check_after_stop()
    assert len(problems) == 1, problems
    assert "still running" in problems[0], problems


def test_each_crash_line_is_reported_once_across_check_and_check_after_stop(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=None)
    monitor = CrashMonitor(handle)
    append_log(handle, "Sep 24 :: SYSERR: during the test\n")
    during_test = monitor.check()
    assert len(during_test) == 1 and "during the test" in during_test[0], during_test

    append_log(
        handle,
        "Sep 24 :: Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...\n"
        "example.cpp:12:5: runtime error: signed integer overflow\n",
    )
    handle.process.returncode = 0  # type: ignore[attr-defined]
    after_stop = monitor.check_after_stop()
    assert after_stop == ["crash marker in log: example.cpp:12:5: runtime error: signed integer overflow"], (
        f"only the line written during shutdown belongs to the post-stop check: {after_stop}"
    )


def test_exit_already_reported_during_the_test_is_not_reported_again_after_stop(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=-11)
    monitor = CrashMonitor(handle)
    assert any("exited" in problem for problem in monitor.check())
    assert monitor.check_after_stop() == [], "the mid-test exit is already the test's failure"


def test_the_fatal_signal_line_is_a_crash_marker(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    append_log(handle, "Sep 24 :: Error: signal 11\n")
    assert CrashMonitor(handle).check() == ["crash marker in log: Sep 24 :: Error: signal 11"]


def test_a_syserr_line_split_across_two_checks_is_reported_once_whole(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    monitor = CrashMonitor(handle)
    append_log(handle, "Sep 24 :: SYSERR: half a")
    assert monitor.check() == [], "an unterminated line waits for the rest"
    append_log(handle, " line\n")
    assert monitor.check() == ["unexpected SYSERR: Sep 24 :: SYSERR: half a line"]
    assert monitor.check() == []


def test_an_unterminated_last_line_is_checked_after_stop(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=0)
    append_log(handle, "Sep 24 :: Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...\nSep 24 :: SYSERR: no newline")
    assert CrashMonitor(handle).check_after_stop() == ["unexpected SYSERR: Sep 24 :: SYSERR: no newline"]


def test_exit_status_zero_without_the_shutdown_notice_is_reported(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=0)
    append_log(handle, "Sep 24 :: Boot db -- DONE.\n")
    assert CrashMonitor(handle).check_after_stop() == [
        "server exited with status 0 without logging the shutdown notice"
    ]


def test_the_shutdown_notice_seen_by_an_earlier_check_still_counts_after_stop(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=None)
    monitor = CrashMonitor(handle)
    append_log(handle, "Sep 24 :: Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...\n")
    monitor.check()
    handle.process.returncode = 0  # type: ignore[attr-defined]
    assert monitor.check_after_stop() == []


# Each requested ending with the other one, whose status and message must not pass for it.
OWN_SHUTDOWN_ENDINGS = [(SHUTDOWN_ENDING, REBOOT_ENDING), (REBOOT_ENDING, SHUTDOWN_ENDING)]


def ended_handle(tmp_path: Path, returncode: int | None, *messages: str) -> ServerHandle:
    """Return a handle whose process has returncode and whose log holds messages as log() writes them."""
    handle = make_handle(tmp_path, returncode=returncode)
    for message in messages:
        append_log(handle, f"Sat Dec 26 22:00:00 :: {message}\n")
    return handle


@pytest.mark.parametrize(("ending", "_other"), OWN_SHUTDOWN_ENDINGS)
def test_an_own_shutdown_with_its_final_message_and_status_is_clean(
    tmp_path: Path, ending: OwnShutdownEnding, _other: OwnShutdownEnding
) -> None:
    handle = ended_handle(tmp_path, ending.exit_status, "Closing all sockets.", ending.final_message)
    monitor = CrashMonitor(handle)
    assert monitor.check_after_own_shutdown(ending) == []
    assert monitor.check_after_stop() == [], "the exit is judged, so the fixture's last check does not report it"


@pytest.mark.parametrize(("ending", "other"), OWN_SHUTDOWN_ENDINGS)
def test_the_other_commands_ending_is_reported(
    tmp_path: Path, ending: OwnShutdownEnding, other: OwnShutdownEnding
) -> None:
    handle = ended_handle(tmp_path, other.exit_status, other.final_message)
    assert CrashMonitor(handle).check_after_own_shutdown(ending) == [
        f"server process exited with status {other.exit_status} after its own shutdown, not {ending.exit_status}",
        f"server exited with status {other.exit_status} without logging {ending.final_message!r}",
    ]


@pytest.mark.parametrize(("ending", "_other"), OWN_SHUTDOWN_ENDINGS)
def test_an_own_shutdown_that_dies_on_a_signal_after_its_final_message_is_reported(
    tmp_path: Path, ending: OwnShutdownEnding, _other: OwnShutdownEnding
) -> None:
    handle = ended_handle(tmp_path, -11, ending.final_message)
    problems = CrashMonitor(handle).check_after_own_shutdown(ending)
    assert problems == [f"server process exited with status -11 after its own shutdown, not {ending.exit_status}"]


@pytest.mark.parametrize(
    "logged",
    [
        "Closing all sockets.",
        "Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...",
        "(GC) Testimm: Normal termination of game.",
        "(GC) Testimm :: Normal termination of game.",
    ],
)
def test_status_zero_without_the_final_message_as_a_whole_line_is_reported(tmp_path: Path, logged: str) -> None:
    handle = ended_handle(tmp_path, 0, logged)
    assert CrashMonitor(handle).check_after_own_shutdown(SHUTDOWN_ENDING) == [
        "server exited with status 0 without logging 'Normal termination of game.'"
    ]


@pytest.mark.parametrize(
    ("line", "problem_start"),
    [
        ("==12==ERROR: AddressSanitizer: heap-use-after-free on address", "crash marker in log"),
        ("Error: signal 11", "crash marker in log"),
        ("Sat Dec 26 22:00:00 :: SYSERR: lost a file", "unexpected SYSERR"),
    ],
)
def test_a_problem_logged_during_an_own_shutdown_is_reported_though_its_ending_is_right(
    tmp_path: Path, line: str, problem_start: str
) -> None:
    handle = ended_handle(tmp_path, 0, SHUTDOWN_ENDING.final_message)
    append_log(handle, line)
    problems = CrashMonitor(handle).check_after_own_shutdown(SHUTDOWN_ENDING)
    assert len(problems) == 1 and problems[0].startswith(problem_start), problems


def test_an_exit_already_reported_is_not_judged_again_as_an_own_shutdown(tmp_path: Path) -> None:
    handle = ended_handle(tmp_path, -11, "Closing all sockets.")
    monitor = CrashMonitor(handle)
    assert monitor.check() == ["server process exited with status -11"]
    assert monitor.check_after_own_shutdown(SHUTDOWN_ENDING) == [], "the exit is already the test's failure"


def test_a_process_still_running_after_its_own_shutdown_is_reported(tmp_path: Path) -> None:
    handle = ended_handle(tmp_path, None, SHUTDOWN_ENDING.final_message)
    assert CrashMonitor(handle).check_after_own_shutdown(SHUTDOWN_ENDING) == [
        "server process still running after its own shutdown"
    ]


def test_a_final_message_seen_by_an_earlier_check_still_counts_for_an_own_shutdown(tmp_path: Path) -> None:
    handle = ended_handle(tmp_path, None, REBOOT_ENDING.final_message)
    monitor = CrashMonitor(handle)
    assert monitor.check() == []
    handle.process.returncode = REBOOT_ENDING.exit_status  # type: ignore[attr-defined]
    assert monitor.check_after_own_shutdown(REBOOT_ENDING) == []


@pytest.mark.parametrize("ending", [SHUTDOWN_ENDING, REBOOT_ENDING])
def test_an_ending_by_command_is_a_problem_for_a_requested_stop(tmp_path: Path, ending: OwnShutdownEnding) -> None:
    handle = ended_handle(tmp_path, ending.exit_status, ending.final_message)
    problems = CrashMonitor(handle).check_after_stop()
    assert len(problems) == 1 and f"status {ending.exit_status}" in problems[0], problems


@pytest.mark.parametrize(
    "marker", ["AddressSanitizer", "LeakSanitizer", "UndefinedBehaviorSanitizer", "runtime error:"]
)
def test_each_sanitizer_marker_is_a_crash_marker_on_its_own(tmp_path: Path, marker: str) -> None:
    handle = make_handle(tmp_path)
    append_log(handle, f"Sep 24 :: {marker} found something\n")
    assert CrashMonitor(handle).check() == [f"crash marker in log: Sep 24 :: {marker} found something"]


def test_expect_syserr_markers_give_their_fragments_in_order() -> None:
    assert expected_syserr_fragments([("first", "second"), ("third",)]) == ("first", "second", "third")


def test_no_expect_syserr_marker_gives_no_fragment() -> None:
    assert expected_syserr_fragments([]) == ()


@pytest.mark.parametrize(
    ("marker_arguments", "complaint"),
    [
        ([()], "not none"),
        ([("",)], "non-empty strings"),
        ([(42,)], "non-empty strings"),
        ([("same",), ("same",)], "twice"),
    ],
)
def test_a_malformed_expect_syserr_marker_is_refused(
    marker_arguments: list[tuple[object, ...]], complaint: str
) -> None:
    with pytest.raises(ValueError, match=complaint):
        expected_syserr_fragments(marker_arguments)


def test_an_expected_syserr_is_not_a_problem_and_counts_as_seen(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("the expected one",))
    append_log(handle, "x :: SYSERR: the expected one, logged\n")
    assert CrashMonitor(handle, expected=expected).check() == []
    assert expected.missing() == []


def test_a_syserr_matching_no_expected_fragment_is_still_reported(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("the expected one",))
    append_log(handle, "x :: SYSERR: the expected one\nx :: SYSERR: something else\n")
    assert CrashMonitor(handle, expected=expected).check() == ["unexpected SYSERR: x :: SYSERR: something else"]
    assert expected.missing() == []


def test_an_expected_syserr_never_logged_is_reported_missing(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("logged", "never logged"))
    append_log(handle, "x :: SYSERR: logged\n")
    assert CrashMonitor(handle, expected=expected).check() == []
    assert expected.missing() == ["expected SYSERR never logged: 'never logged'"]


def test_an_expected_fragment_on_a_line_without_syserr_does_not_count(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("nesting limit",))
    append_log(handle, "x :: SCRIPT ERROR: nesting limit\n")
    assert CrashMonitor(handle, expected=expected).check() == []
    assert expected.missing() == ["expected SYSERR never logged: 'nesting limit'"]


def test_an_expected_fragment_in_a_crash_marker_line_is_still_a_crash(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("SYSERR",))
    append_log(handle, "==1==ERROR: AddressSanitizer: SYSERR in the report\n")
    assert CrashMonitor(handle, expected=expected).check() == [
        "crash marker in log: ==1==ERROR: AddressSanitizer: SYSERR in the report"
    ]


def test_an_expected_syserr_logged_during_the_stop_counts(tmp_path: Path) -> None:
    handle = make_handle(tmp_path, returncode=0)
    expected = ExpectedSyserrs(("while saving",))
    append_log(
        handle, "Sep 24 :: Received SIGHUP, SIGINT, or SIGTERM.  Shutting down...\nSep 24 :: SYSERR: while saving"
    )
    assert CrashMonitor(handle, expected=expected).check_after_stop() == []
    assert expected.missing() == []


def test_an_expected_syserr_seen_before_a_restart_counts_for_the_test(tmp_path: Path) -> None:
    first_boot = tmp_path / "first"
    second_boot = tmp_path / "second"
    first_boot.mkdir()
    second_boot.mkdir()
    expected = ExpectedSyserrs(("before the restart", "after the restart"))
    first_handle = make_handle(first_boot, returncode=0)
    append_log(first_handle, "x :: SYSERR: before the restart\nx :: Received SIGHUP, SIGINT, or SIGTERM.\n")
    assert CrashMonitor(first_handle, expected=expected).check_after_stop() == []
    second_handle = make_handle(second_boot)
    append_log(second_handle, "x :: SYSERR: after the restart\n")
    assert CrashMonitor(second_handle, expected=expected).check() == []
    assert expected.missing() == []


def test_an_allowed_syserr_that_is_also_expected_counts_as_seen(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("both",))
    append_log(handle, "x :: SYSERR: both lists\n")
    assert CrashMonitor(handle, allowed_syserr_fragments=("both",), expected=expected).check() == []
    assert expected.missing() == []


def test_one_line_holding_two_expected_fragments_counts_for_both(tmp_path: Path) -> None:
    handle = make_handle(tmp_path)
    expected = ExpectedSyserrs(("nesting", "limit"))
    append_log(handle, "x :: SYSERR: nesting limit\n")
    assert CrashMonitor(handle, expected=expected).check() == []
    assert expected.missing() == []
