"""Tests for the Stop hook: when it blocks, when it lets an agent stop, and that it never traps one."""

from __future__ import annotations

import contextlib
import io
import json
import os
import tempfile
import unittest
from pathlib import Path
from typing import List, Optional, Tuple
from unittest import mock

from scripts.lint import stop_hook
from scripts.lint.changed_lines import BASE_ENVIRONMENT_VARIABLE
from scripts.lint.changed_lines_tests import make_repository, run_git, write_file
from scripts.lint.findings import Finding, Severity, guide_section
from scripts.lint.stop_hook import MAX_STOPS_WITHOUT_PROGRESS, StopState, decide_stop

# The source every temporary repository commits; the Stop hook tests never lint it for real.
BASE_SOURCE = "int compute(int value)\n{\n    return value;\n}\n"

# The session id the main tests send, which names their state file.
SESSION_ID = "test-session"


def make_finding(line: int, severity: Severity = Severity.BLOCKING, rule: str = "missing-braces") -> Finding:
    """A finding in src/compute.cpp on line with the given severity and rule."""
    return Finding(
        path="src/compute.cpp",
        line=line,
        rule=rule,
        message="put the statement in braces",
        guide_section=guide_section(1),
        severity=severity,
    )


def run_main(payload: object) -> Tuple[int, str, str]:
    """Runs the hook's main with payload (JSON-encoded unless a string) on stdin; returns its exit code, stdout and stderr."""
    stdin_text = payload if isinstance(payload, str) else json.dumps(payload)
    captured_stdout = io.StringIO()
    captured_stderr = io.StringIO()
    with mock.patch("sys.stdin", io.StringIO(stdin_text)):
        with contextlib.redirect_stdout(captured_stdout), contextlib.redirect_stderr(captured_stderr):
            exit_code = stop_hook.main()
    return exit_code, captured_stdout.getvalue(), captured_stderr.getvalue()


def stop_payload(repo_root: Path, stop_hook_active: bool = False) -> dict:
    """The Stop payload an agent working in repo_root sends."""
    return {"session_id": SESSION_ID, "cwd": str(repo_root), "stop_hook_active": stop_hook_active}


def hook_output(stdout_text: str) -> Optional[dict]:
    """The hook's one-line JSON output, or None when it printed nothing."""
    if not stdout_text:
        return None
    lines = stdout_text.splitlines()
    assert len(lines) == 1, stdout_text
    return json.loads(lines[0])


class DecideStopTest(unittest.TestCase):
    def test_blocking_findings_block_with_the_findings_as_reason(self) -> None:
        output, new_state = decide_stop([make_finding(3)], StopState())
        self.assertIsNotNone(output)
        self.assertEqual(output["decision"], "block")
        self.assertTrue(output["reason"].startswith(stop_hook.BLOCK_LEAD))
        self.assertIn("src/compute.cpp:3: [blocking] missing-braces:", output["reason"])
        self.assertNotIn(stop_hook.ADVISORY_HEADING, output["reason"])
        self.assertEqual((new_state.blocked_stops, new_state.last_blocking_count), (1, 1))
        self.assertFalse(new_state.advisory_shown)
        self.assertEqual(len(new_state.last_blocking_keys), 1)

    def test_a_block_limits_the_agent_to_lines_it_wrote(self) -> None:
        output, _ = decide_stop([make_finding(3)], StopState())
        self.assertIn("only on lines you wrote or changed in this session", output["reason"])
        self.assertIn("say which ones you left", output["reason"])

    def test_advisory_findings_ride_along_in_a_block(self) -> None:
        findings = [make_finding(3), make_finding(7, Severity.ADVISORY, "parse-error")]
        output, _ = decide_stop(findings, StopState())
        reason_lines = output["reason"].splitlines()
        advisory_heading_index = reason_lines.index(stop_hook.ADVISORY_HEADING)
        blocking_index = next(index for index, line in enumerate(reason_lines) if "[blocking]" in line)
        advisory_index = next(index for index, line in enumerate(reason_lines) if "[advisory]" in line)
        self.assertLess(blocking_index, advisory_heading_index)
        self.assertLess(advisory_heading_index, advisory_index)

    def test_shrinking_findings_reset_the_counter(self) -> None:
        state = StopState(blocked_stops=2, last_blocking_count=3)
        output, new_state = decide_stop([make_finding(3), make_finding(4)], state)
        self.assertEqual(output["decision"], "block")
        self.assertEqual(new_state.blocked_stops, 1)
        self.assertEqual(new_state.last_blocking_count, 2)

    def test_three_stops_without_progress_let_the_agent_stop(self) -> None:
        state = StopState()
        findings = [make_finding(3), make_finding(4)]
        for attempt in range(MAX_STOPS_WITHOUT_PROGRESS):
            output, state = decide_stop(findings, state)
            self.assertEqual(output["decision"], "block", f"attempt {attempt + 1}")
        output, state = decide_stop(findings, state)
        self.assertNotIn("decision", output)
        self.assertTrue(output["systemMessage"].startswith(f"Style findings remain after {MAX_STOPS_WITHOUT_PROGRESS} attempts: "))
        self.assertIn("src/compute.cpp:3: [blocking]", output["systemMessage"])

    def test_advisory_only_findings_are_shown_once(self) -> None:
        findings = [make_finding(7, Severity.ADVISORY, "parse-error")]
        first_output, state = decide_stop(findings, StopState())
        second_output, state = decide_stop(findings, state)
        self.assertNotIn("decision", first_output)
        self.assertIn("src/compute.cpp:7: [advisory] parse-error:", first_output["systemMessage"])
        self.assertTrue(state.advisory_shown)
        self.assertIsNone(second_output)

    def test_no_findings_is_silent(self) -> None:
        output, new_state = decide_stop([], StopState(blocked_stops=2, last_blocking_count=1, advisory_shown=True))
        self.assertIsNone(output)
        self.assertEqual(new_state, StopState())

    def test_a_long_list_is_cut_at_the_listing_limit(self) -> None:
        findings = [make_finding(line) for line in range(1, stop_hook.MAX_LISTED_FINDINGS + 6)]
        output, _ = decide_stop(findings, StopState())
        listed = [line for line in output["reason"].splitlines() if "[blocking]" in line]
        self.assertEqual(len(listed), stop_hook.MAX_LISTED_FINDINGS)
        self.assertIn("... and 5 more (run make lint)", output["reason"])


class MainTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        # The temporary repository the fake agent works in.
        self.repo_root = Path(folder.name)
        make_repository(self.repo_root, {"src/compute.cpp": BASE_SOURCE})
        environment = mock.patch.dict(os.environ)
        environment.start()
        self.addCleanup(environment.stop)
        os.environ.pop(BASE_ENVIRONMENT_VARIABLE, None)
        os.environ.pop(stop_hook.SKIP_ENVIRONMENT_VARIABLE, None)

    def state_file(self) -> Path:
        """Where the hook keeps this test's session state."""
        return self.repo_root / ".git" / stop_hook.STATE_FOLDER / f"stop-{SESSION_ID}.json"

    def test_an_unresolvable_base_never_blocks(self) -> None:
        exit_code, stdout_text, _ = run_main(stop_payload(self.repo_root))
        output = hook_output(stdout_text)
        self.assertEqual(exit_code, 0)
        self.assertNotIn("decision", output)
        self.assertIn(BASE_ENVIRONMENT_VARIABLE, output["systemMessage"])

    def test_the_unresolvable_base_message_is_shown_once_per_session(self) -> None:
        _, first_stdout, _ = run_main(stop_payload(self.repo_root))
        _, second_stdout, _ = run_main(stop_payload(self.repo_root, stop_hook_active=True))
        _, third_stdout, _ = run_main(stop_payload(self.repo_root))
        other_session = dict(stop_payload(self.repo_root), session_id="other-session")
        _, other_session_stdout, _ = run_main(other_session)
        self.assertIn(BASE_ENVIRONMENT_VARIABLE, hook_output(first_stdout)["systemMessage"])
        self.assertEqual(second_stdout, "")
        self.assertEqual(third_stdout, "")
        self.assertIn(BASE_ENVIRONMENT_VARIABLE, hook_output(other_session_stdout)["systemMessage"])

    def test_a_clean_stop_keeps_the_base_message_shown(self) -> None:
        run_main(stop_payload(self.repo_root))
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        with mock.patch.object(stop_hook, "fast_tier_findings", return_value=[]):
            run_main(stop_payload(self.repo_root))
        del os.environ[BASE_ENVIRONMENT_VARIABLE]
        _, stdout_text, _ = run_main(stop_payload(self.repo_root))
        self.assertEqual(stdout_text, "")

    def test_the_skip_variable_lets_the_agent_stop_silently(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        os.environ[stop_hook.SKIP_ENVIRONMENT_VARIABLE] = "1"
        with mock.patch.object(stop_hook, "fast_tier_findings", return_value=[make_finding(3)]) as fast_tier:
            exit_code, stdout_text, stderr_text = run_main(stop_payload(self.repo_root))
        self.assertEqual((exit_code, stdout_text, stderr_text), (0, "", ""))
        fast_tier.assert_not_called()

    def test_another_skip_value_still_checks(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        os.environ[stop_hook.SKIP_ENVIRONMENT_VARIABLE] = "0"
        with mock.patch.object(stop_hook, "fast_tier_findings", return_value=[make_finding(3)]):
            _, stdout_text, _ = run_main(stop_payload(self.repo_root))
        self.assertEqual(hook_output(stdout_text)["decision"], "block")

    def test_a_crash_inside_the_linter_lets_the_agent_stop(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        with mock.patch.object(stop_hook, "fast_tier_findings", side_effect=RuntimeError("linter exploded")):
            exit_code, stdout_text, stderr_text = run_main(stop_payload(self.repo_root))
        self.assertEqual(exit_code, 0)
        self.assertEqual(stdout_text, "")
        self.assertIn("linter exploded", stderr_text)

    def test_a_fresh_stop_starts_a_new_count_and_a_continuation_keeps_it(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        exhausted_state = {"blocked_stops": MAX_STOPS_WITHOUT_PROGRESS, "last_blocking_count": 1, "advisory_shown": False}
        with mock.patch.object(stop_hook, "fast_tier_findings", return_value=[make_finding(3)]):
            self.state_file().parent.mkdir(parents=True, exist_ok=True)
            self.state_file().write_text(json.dumps(exhausted_state), encoding="utf-8")
            _, continuation_stdout, _ = run_main(stop_payload(self.repo_root, stop_hook_active=True))
            self.state_file().write_text(json.dumps(exhausted_state), encoding="utf-8")
            _, fresh_stdout, _ = run_main(stop_payload(self.repo_root, stop_hook_active=False))
        self.assertNotIn("decision", hook_output(continuation_stdout))
        self.assertEqual(hook_output(fresh_stdout)["decision"], "block")
        self.assertEqual(json.loads(self.state_file().read_text(encoding="utf-8"))["blocked_stops"], 1)

    def stops_after_each_message(self, findings_by_message: List[List[Finding]]) -> List[int]:
        """How often each user message's agent is sent back, when it never fixes anything."""
        blocked_counts = []
        for findings in findings_by_message:
            blocked = 0
            with mock.patch.object(stop_hook, "fast_tier_findings", return_value=findings):
                _, stdout_text, _ = run_main(stop_payload(self.repo_root, stop_hook_active=False))
                while "decision" in (hook_output(stdout_text) or {}):
                    blocked += 1
                    _, stdout_text, _ = run_main(stop_payload(self.repo_root, stop_hook_active=True))
            blocked_counts.append(blocked)
        return blocked_counts

    def test_a_finding_the_agent_gave_up_on_does_not_cost_turns_again(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        # The line moves between messages, as it does when code above it is edited.
        same_finding = [[make_finding(3)], [make_finding(3)], [make_finding(9)]]
        self.assertEqual(self.stops_after_each_message(same_finding), [MAX_STOPS_WITHOUT_PROGRESS, 0, 0])

    def test_a_new_finding_starts_a_new_count(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        another_kind = [[make_finding(3)], [make_finding(3), make_finding(5, rule="short-name")]]
        one_more = [[make_finding(3)], [make_finding(3), make_finding(5)]]
        for messages in (another_kind, one_more):
            with self.subTest(messages=messages):
                self.state_file().unlink(missing_ok=True)
                expected = [MAX_STOPS_WITHOUT_PROGRESS, MAX_STOPS_WITHOUT_PROGRESS]
                self.assertEqual(self.stops_after_each_message(messages), expected)

    def test_an_unedited_checkout_ahead_of_its_base_is_not_blocked(self) -> None:
        run_git(self.repo_root, "tag", "stale")
        write_file(self.repo_root, "src/compute.cpp", BASE_SOURCE + "int merged(int a) { return a; }\n")
        run_git(self.repo_root, "commit", "--quiet", "--all", "-m", "someone else's merged change")
        run_git(self.repo_root, "update-ref", "refs/remotes/origin/someone", "HEAD")
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "stale"
        seen = []
        with mock.patch.object(
            stop_hook, "fast_tier_findings", side_effect=lambda _root, _base, _staged, changed: seen.append(changed) or []
        ):
            _, stdout_text, _ = run_main(stop_payload(self.repo_root))
        self.assertEqual(stdout_text, "")
        self.assertEqual(seen, [{}])

    def test_a_clean_stop_deletes_the_state(self) -> None:
        os.environ[BASE_ENVIRONMENT_VARIABLE] = "HEAD"
        with mock.patch.object(stop_hook, "fast_tier_findings", return_value=[make_finding(3)]):
            run_main(stop_payload(self.repo_root))
        self.assertTrue(self.state_file().is_file())
        with mock.patch.object(stop_hook, "fast_tier_findings", return_value=[]):
            exit_code, stdout_text, _ = run_main(stop_payload(self.repo_root, stop_hook_active=True))
        self.assertEqual(exit_code, 0)
        self.assertEqual(stdout_text, "")
        self.assertFalse(self.state_file().exists())

    def test_input_that_is_not_json_is_ignored(self) -> None:
        exit_code, stdout_text, _ = run_main("not json")
        self.assertEqual(exit_code, 0)
        self.assertEqual(stdout_text, "")

    def test_a_session_id_cannot_leave_the_state_folder(self) -> None:
        self.assertEqual(stop_hook.state_file_name("../../etc/passwd"), "stop-etcpasswd.json")
        self.assertEqual(stop_hook.state_file_name("///"), "stop-unknown.json")


if __name__ == "__main__":
    unittest.main()
