"""Reports a server's crash evidence from its log and process state.

The evidence is crashes, unexpected SYSERR lines and expected SYSERR lines never logged.
"""

from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass
from typing import Callable, Optional

from rots_harness.launcher import ServerHandle

# SYSERR fragments a harness boot is known to print; a clean boot prints none.
# Add an entry only with the reason it is harmless.
DEFAULT_ALLOWED: tuple[str, ...] = ()
# Parts of the lines sanitizer runtimes write when they find an error.
SANITIZER_PARTS = ("AddressSanitizer", "LeakSanitizer", "UndefinedBehaviorSanitizer", "runtime error:")
# sigsegv_handler() in comm.cpp prints this ahead of its backtrace.
SIGNAL_ERROR_PART = "Error: signal"
# The game loop logs this when SIGHUP, SIGINT or SIGTERM stops the server; it is not a crash.
SHUTDOWN_SIGNAL_LINE = "Received SIGHUP, SIGINT, or SIGTERM"
# What log() writes between a line's time and its message (utility.cpp).
LOG_MESSAGE_SEPARATOR = " :: "


@dataclass(frozen=True)
class OwnShutdownEnding:
    """How a server that a command told to shut down ends when nothing goes wrong."""

    # The last message the server logs, which is the line's whole message.
    final_message: str
    # The status the server then exits with.
    exit_status: int


# How the server ends after `shutdown` (run_the_game, comm.cpp).
SHUTDOWN_ENDING = OwnShutdownEnding("Normal termination of game.", 0)
# How the server ends after `shutdown reboot` (run_the_game, comm.cpp).
REBOOT_ENDING = OwnShutdownEnding("Rebooting.", 52)
# The final messages the monitor looks for in every log line.
OWN_SHUTDOWN_MESSAGES = (SHUTDOWN_ENDING.final_message, REBOOT_ENDING.final_message)


def expected_syserr_fragments(marker_arguments: Iterable[tuple[object, ...]]) -> tuple[str, ...]:
    """Return the SYSERR fragments a test's @pytest.mark.expect_syserr(...) markers name.

    They come in order, each once.

    marker_arguments holds each marker's positional arguments. Raises ValueError for a marker with
    no fragment, a fragment that is not a non-empty string, or a fragment named twice.
    """
    fragments: list[str] = []
    for arguments in marker_arguments:
        if not arguments:
            raise ValueError("@pytest.mark.expect_syserr takes one or more SYSERR fragments, not none")
        for fragment in arguments:
            if not isinstance(fragment, str) or not fragment:
                raise ValueError(f"@pytest.mark.expect_syserr takes non-empty strings, not {fragment!r}")
            if fragment in fragments:
                raise ValueError(f"@pytest.mark.expect_syserr names {fragment!r} twice")
            fragments.append(fragment)
    return tuple(fragments)


class ExpectedSyserrs:
    """The SYSERR fragments one test expects, and which of them a SYSERR line has matched.

    One instance serves every server the test boots, so a fragment logged before a restart counts.
    """

    def __init__(self, fragments: tuple[str, ...] = ()) -> None:
        # What the test's @pytest.mark.expect_syserr(...) markers name, in order.
        self._fragments = fragments
        # The fragments a SYSERR line has contained so far.
        self._seen: set[str] = set()

    def record(self, line: str) -> bool:
        """Mark every fragment line contains as seen; return whether line contained any."""
        contained = {fragment for fragment in self._fragments if fragment in line}
        self._seen |= contained
        return bool(contained)

    def missing(self) -> list[str]:
        """Return one problem per expected fragment no SYSERR line has contained.

        The problems come in marker order.
        """
        return [
            f"expected SYSERR never logged: {fragment!r}" for fragment in self._fragments if fragment not in self._seen
        ]


class CrashMonitor:
    """Watches one server for crash evidence, reporting each log line and exit at most once."""

    def __init__(
        self,
        handle: ServerHandle,
        allowed_syserr_fragments: tuple[str, ...] = DEFAULT_ALLOWED,
        expected: ExpectedSyserrs | None = None,
    ) -> None:
        # The server whose log and process are inspected.
        self._handle = handle
        # A SYSERR line containing any of these fragments is not reported.
        self._allowed = allowed_syserr_fragments
        # The SYSERRs the test expects: a line matching one is recorded there instead of reported.
        self._expected = expected if expected is not None else ExpectedSyserrs()
        # Bytes of the log already inspected; each check reads only what follows.
        self._log_offset = 0
        # Whether the process's exit is dealt with, so no later check reports it: check() reported
        # it, or check_after_own_shutdown() judged it.
        self._exit_reported = False
        # Whether any read has seen the shutdown notice that makes an exit status of 0 clean.
        self._shutdown_notice_seen = False
        # The OWN_SHUTDOWN_MESSAGES any read has seen logged.
        self._own_shutdown_messages_seen: set[str] = set()

    def check(self) -> list[str]:
        """Return the problems since the last check.

        They are crash markers, unexpected SYSERRs, and a process exit.
        """
        problems = self._log_problems()
        status = self._handle.exit_status()
        if status is not None and not self._exit_reported:
            self._exit_reported = True
            problems.append(f"server process exited with status {status}")
        return problems

    def check_after_stop(self) -> list[str]:
        """Return the problems once the launcher has stopped the server.

        Reports crash markers and unexpected SYSERRs written since the last check, including an
        unterminated last line (the shutdown notice is expected), a process that has not exited,
        any exit status other than 0, and status 0 without the shutdown notice in the log. An exit
        check() already reported is not reported again.
        """
        problems = self._log_problems(ignore_line=lambda line: SHUTDOWN_SIGNAL_LINE in line, include_unterminated=True)
        if self._exit_reported:
            return problems
        status = self._handle.exit_status()
        if status is None:
            problems.append("server process still running after stop")
        elif status != 0:
            problems.append(f"server process exited with status {status} after stop")
        elif not self._shutdown_notice_seen:
            # A requested stop logs the notice before exit(0), but diesig() in signals.cpp ends
            # the server on SIGILL, SIGFPE or SIGBUS with exit(0) and no log line, so 0 alone is
            # not clean.
            problems.append("server exited with status 0 without logging the shutdown notice")
        return problems

    def check_after_own_shutdown(self, ending: OwnShutdownEnding) -> list[str]:
        """Return the problems once a server told to shut down by a command has ended by itself.

        Reports what check_after_stop() reports from the log, a process that has not exited, any
        exit status other than ending's, and ending's final message missing from the log. The exit
        is then judged: a later check does not report it. An exit check() already reported is not
        reported again.
        """
        problems = self._log_problems(include_unterminated=True)
        if self._exit_reported:
            return problems

        status = self._handle.exit_status()
        if status is None:
            problems.append("server process still running after its own shutdown")
            return problems

        self._exit_reported = True
        if status != ending.exit_status:
            problems.append(
                f"server process exited with status {status} after its own shutdown, not {ending.exit_status}"
            )
        # diesig() in signals.cpp exits with 0 as `shutdown` does, but logs no final message.
        if ending.final_message not in self._own_shutdown_messages_seen:
            problems.append(f"server exited with status {status} without logging {ending.final_message!r}")
        return problems

    def _log_problems(
        self, ignore_line: Optional[Callable[[str], bool]] = None, include_unterminated: bool = False
    ) -> list[str]:
        """Return the problems in the log lines written since the last read.

        Lines ignore_line accepts are skipped.
        """
        problems: list[str] = []
        for line in self._new_lines(include_unterminated):
            if SHUTDOWN_SIGNAL_LINE in line:
                self._shutdown_notice_seen = True
            # The whole message has to match, so a line quoting a player's words does not count.
            _time, _separator, message = line.strip().partition(LOG_MESSAGE_SEPARATOR)
            if message in OWN_SHUTDOWN_MESSAGES:
                self._own_shutdown_messages_seen.add(message)
            if ignore_line is not None and ignore_line(line):
                continue
            if any(part in line for part in SANITIZER_PARTS) or SIGNAL_ERROR_PART in line:
                problems.append(f"crash marker in log: {line.strip()}")
            elif "SYSERR" in line:
                # Recorded first, so a line that is also on the allow-list still counts as seen.
                matched_expected = self._expected.record(line)
                if not matched_expected and not any(fragment in line for fragment in self._allowed):
                    problems.append(f"unexpected SYSERR: {line.strip()}")
        return problems

    def _new_lines(self, include_unterminated: bool) -> list[str]:
        """Return the complete log lines written since the last read.

        None while the log does not exist.

        A line still missing its newline is left for the next read, unless include_unterminated
        asks for it now because the server has stopped writing.
        """
        if not self._handle.log_path.exists():
            return []
        data = self._handle.log_path.read_bytes()
        fresh = data[self._log_offset:]
        if not include_unterminated:
            fresh = fresh[:fresh.rfind(b"\n") + 1]
        self._log_offset += len(fresh)
        return fresh.decode("latin-1", errors="replace").splitlines()
