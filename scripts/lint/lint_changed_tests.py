"""Tests for the command line: the fast tier, the exit codes, the reports and the deep-tier fallback."""

from __future__ import annotations

import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from scripts.lint import lint_changed
from scripts.lint.changed_lines import BASE_ENVIRONMENT_VARIABLE
from scripts.lint.changed_lines_tests import run_git, write_file
from scripts.lint.findings import MARKDOWN_TABLE_HEADER, Severity, guide_section
from scripts.lint.format_check_tests import (
    FORMATTED_EDIT_SOURCE,
    FORMATTER_AVAILABLE,
    UNBRACED_IF_SOURCE,
    make_formatted_repository,
)

# The root of the repository holding the linter, so a subprocess can import scripts.lint.
LINTER_ROOT = Path(__file__).resolve().parents[2]

# A formatter configuration clang-format rejects, standing in for a broken or too-new .clang-format.
BROKEN_CLANG_FORMAT = "BasedOnStyle: Bogus\n"

# A formatter configuration with a key clang-format does not know, as an older clang-format
# reads a newer .clang-format.
UNKNOWN_KEY_CLANG_FORMAT = "BasedOnStyle: WebKit\nOptionFromTheFuture: true\n"

# A correctly formatted edit that calls a banned function on line 4.
BANNED_CALL_SOURCE = (
    "int compute(int value)\n{\n    char text[16];\n    sprintf(text, \"%d\", value);\n    return value;\n}\n"
)

# The summary line of a report with no blocking finding; without tree-sitter one advisory says so.
NO_BLOCKING_SUMMARY = r"^0 blocking, \d+ advisory$"


def run_cli(repo_root: Path, *arguments: str) -> subprocess.CompletedProcess:
    """Runs the linter's command line in repo_root, as a user would, and returns the finished process."""
    environment = dict(os.environ)
    environment["PYTHONPATH"] = str(LINTER_ROOT)
    environment.pop(BASE_ENVIRONMENT_VARIABLE, None)
    return subprocess.run(
        [sys.executable, "-m", "scripts.lint.lint_changed", *arguments],
        cwd=repo_root,
        env=environment,
        check=False,
        capture_output=True,
        text=True,
    )


@unittest.skipUnless(FORMATTER_AVAILABLE, "git clang-format is not installed")
class CommandLineTest(unittest.TestCase):
    def test_cli_exits_one_on_a_blocking_finding_and_zero_with_report_only(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            blocking_run = run_cli(repo_root, "--base", "HEAD")
            report_only_run = run_cli(repo_root, "--base", "HEAD", "--report-only")
        self.assertEqual(blocking_run.returncode, 1, blocking_run.stderr)
        self.assertIn("src/compute.cpp:3: [blocking] format:", blocking_run.stdout)
        self.assertRegex(blocking_run.stdout.splitlines()[-1], r"^[1-9]\d* blocking, \d+ advisory$")
        self.assertEqual(report_only_run.returncode, 0, report_only_run.stderr)
        self.assertEqual(report_only_run.stdout, blocking_run.stdout)

    def test_a_clean_change_exits_zero(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE)
            clean_run = run_cli(repo_root, "--base", "HEAD")
        self.assertEqual(clean_run.returncode, 0, clean_run.stderr)
        self.assertNotIn("[blocking]", clean_run.stdout)
        self.assertRegex(clean_run.stdout.splitlines()[-1], NO_BLOCKING_SUMMARY)

    def test_cli_markdown_report_has_a_table_row_per_finding(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            findings = lint_changed.run_fast_tier(repo_root, "HEAD", False)
            markdown_run = run_cli(repo_root, "--base", "HEAD", "--report", "markdown", "--report-only")
        table_lines = [line for line in markdown_run.stdout.splitlines() if line.startswith("| ")]
        self.assertEqual(markdown_run.returncode, 0, markdown_run.stderr)
        self.assertGreater(len(findings), 0)
        self.assertEqual(table_lines[: len(MARKDOWN_TABLE_HEADER)], list(MARKDOWN_TABLE_HEADER))
        self.assertEqual(len(table_lines) - len(MARKDOWN_TABLE_HEADER), len(findings))
        self.assertNotIn(" blocking, ", markdown_run.stdout)

    def test_staged_mode_ignores_unstaged_edits(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE)
            run_git(repo_root, "add", "src/compute.cpp")
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            staged_run = run_cli(repo_root, "--staged")
            working_tree_run = run_cli(repo_root, "--base", "HEAD")
        self.assertEqual(staged_run.returncode, 0, staged_run.stdout + staged_run.stderr)
        self.assertNotIn("[blocking]", staged_run.stdout)
        self.assertRegex(staged_run.stdout.splitlines()[-1], NO_BLOCKING_SUMMARY)
        self.assertEqual(working_tree_run.returncode, 1)

    def test_a_deleted_file_is_skipped(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            (repo_root / "src/compute.cpp").unlink()
            deleted_run = run_cli(repo_root, "--base", "HEAD")
        self.assertEqual(deleted_run.returncode, 0, deleted_run.stderr)


    def test_a_failing_formatter_is_an_advisory_that_does_not_block(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, ".clang-format", BROKEN_CLANG_FORMAT)
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE)
            failing_run = run_cli(repo_root, "--base", "HEAD")
        self.assertEqual(failing_run.returncode, 0, failing_run.stdout + failing_run.stderr)
        self.assertIn("[advisory] formatter-failed:", failing_run.stdout)
        self.assertNotIn("[blocking]", failing_run.stdout)
        self.assertIn("Bogus", failing_run.stderr)
        self.assertNotIn(lint_changed.FORMATTER_VERSION_HINT, failing_run.stdout)

    def test_an_unknown_formatter_key_names_the_version_needed(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, ".clang-format", UNKNOWN_KEY_CLANG_FORMAT)
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE)
            failing_run = run_cli(repo_root, "--base", "HEAD")
        self.assertEqual(failing_run.returncode, 0, failing_run.stdout + failing_run.stderr)
        advisory_lines = [line for line in failing_run.stdout.splitlines() if "[advisory] formatter-failed:" in line]
        self.assertEqual(len(advisory_lines), 1, failing_run.stdout)
        self.assertIn("(needs clang-format 18 or later)", advisory_lines[0])

    def test_other_checks_still_block_when_the_formatter_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, ".clang-format", BROKEN_CLANG_FORMAT)
            write_file(repo_root, "src/compute.cpp", BANNED_CALL_SOURCE)
            failing_run = run_cli(repo_root, "--base", "HEAD")
        self.assertEqual(failing_run.returncode, 1, failing_run.stdout + failing_run.stderr)
        self.assertIn("[blocking] banned-call:", failing_run.stdout)
        self.assertIn("[advisory] formatter-failed:", failing_run.stdout)


class BaseResolutionTest(unittest.TestCase):
    def test_an_unresolvable_base_exits_two_naming_the_variable(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            unresolved_run = run_cli(repo_root)
        self.assertEqual(unresolved_run.returncode, 2)
        self.assertIn(BASE_ENVIRONMENT_VARIABLE, unresolved_run.stderr)


class CrashTest(unittest.TestCase):
    def test_a_crashing_check_exits_three_not_the_blocking_code(self) -> None:
        captured_stdout = io.StringIO()
        captured_stderr = io.StringIO()
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE)
            with mock.patch.object(lint_changed, "_repository_root", return_value=repo_root), mock.patch.object(
                lint_changed, "lexical_findings", side_effect=ValueError("check exploded")
            ):
                with contextlib.redirect_stdout(captured_stdout), contextlib.redirect_stderr(captured_stderr):
                    exit_code = lint_changed.main(["--base", "HEAD"])
        self.assertEqual(exit_code, lint_changed.EXIT_CRASHED)
        self.assertEqual(lint_changed.EXIT_CRASHED, 3)
        self.assertNotEqual(exit_code, lint_changed.EXIT_BLOCKING)
        self.assertIn("check exploded", captured_stderr.getvalue())


class DeepTierTest(unittest.TestCase):
    def test_a_missing_deep_tier_gives_one_advisory(self) -> None:
        with mock.patch.object(lint_changed.importlib, "import_module", side_effect=ImportError("no tidy_check")):
            findings = lint_changed.deep_tier_findings(Path("."), Path("build"), {"src/compute.cpp": {4, 2}})
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line, finding.rule), ("src/compute.cpp", 2, "deep-tier-missing"))
        self.assertIs(finding.severity, Severity.ADVISORY)
        self.assertEqual(finding.guide_section, guide_section(14))

    def test_the_deep_tier_is_called_with_the_build_folder_and_changes(self) -> None:
        tidy_module = mock.Mock()
        tidy_module.tidy_findings.return_value = []
        changed = {"src/compute.cpp": {2}}
        with mock.patch.object(lint_changed.importlib, "import_module", return_value=tidy_module):
            findings = lint_changed.deep_tier_findings(Path("/repo"), Path("/repo/build"), changed)
        self.assertEqual(findings, [])
        tidy_module.tidy_findings.assert_called_once_with(Path("/repo"), Path("/repo/build"), changed)


    def test_a_failing_deep_tier_gives_one_advisory(self) -> None:
        tidy_module = mock.Mock()
        tidy_module.tidy_findings.side_effect = RuntimeError("clang-tidy crashed\nwith a long trace")
        captured_error = io.StringIO()
        with contextlib.redirect_stderr(captured_error):
            with mock.patch.object(lint_changed.importlib, "import_module", return_value=tidy_module):
                findings = lint_changed.deep_tier_findings(Path("."), Path("build"), {"src/compute.cpp": {4, 2}})
        self.assertIn("with a long trace", captured_error.getvalue())
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line, finding.rule), ("src/compute.cpp", 2, "deep-tier-failed"))
        self.assertIs(finding.severity, Severity.ADVISORY)
        self.assertEqual(finding.guide_section, guide_section(14))
        self.assertIn("clang-tidy crashed", finding.message)
        self.assertNotIn("long trace", finding.message)


if __name__ == "__main__":
    unittest.main()
