"""Tests for the format check: clang-format's rewrites of changed lines become blocking findings."""

from __future__ import annotations

import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from scripts.lint import format_check
from scripts.lint.changed_lines import staged_changes, working_tree_changes
from scripts.lint.changed_lines_tests import make_repository, run_git, write_file
from scripts.lint.findings import Severity, guide_section

# The repository's own formatter configuration, copied into every temporary repository.
CLANG_FORMAT_CONFIG = Path(__file__).resolve().parents[2] / ".clang-format"

# A small, correctly formatted function the tests edit.
BASE_SOURCE = "int compute(int value)\n{\n    return value;\n}\n"

# BASE_SOURCE with an unbraced if added on line 3.
UNBRACED_IF_SOURCE = "int compute(int value)\n{\n    if (value > 0) return value;\n    return value;\n}\n"

# BASE_SOURCE with a correctly formatted line added on line 3.
FORMATTED_EDIT_SOURCE = "int compute(int value)\n{\n    int doubled = value * 2;\n    return doubled;\n}\n"

# A source path git quotes in diff headers unless core.quotePath is off.
NON_ASCII_PATH = "src/na\u00efve.cpp"

# Whether git clang-format can run here; the git-backed tests need it.
FORMATTER_AVAILABLE = format_check.formatter_command() is not None


def make_formatted_repository(repo_root: Path) -> None:
    """A repository holding BASE_SOURCE as src/compute.cpp beside the repository's .clang-format."""
    make_repository(repo_root, {"src/compute.cpp": BASE_SOURCE})
    shutil.copyfile(CLANG_FORMAT_CONFIG, repo_root / ".clang-format")
    run_git(repo_root, "add", ".clang-format")
    run_git(repo_root, "commit", "--quiet", "-m", "formatter configuration")


@unittest.skipUnless(FORMATTER_AVAILABLE, "git clang-format is not installed")
class FormatFindingsTest(unittest.TestCase):
    def test_an_unbraced_if_is_a_blocking_format_finding(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line, finding.rule), ("src/compute.cpp", 3, "format"))
        self.assertIs(finding.severity, Severity.BLOCKING)
        self.assertEqual(finding.guide_section, guide_section(1))
        self.assertIn("if (value > 0) {", finding.message)

    def test_formatting_outside_changed_lines_is_not_reported(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            findings = format_check.format_findings(repo_root, "HEAD", False, {"src/compute.cpp": {5}})
        self.assertEqual(findings, [])

    def test_a_crlf_file_edit_gives_no_line_ending_finding(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", BASE_SOURCE, newline="\r\n")
            run_git(repo_root, "commit", "--quiet", "--all", "-m", "crlf")
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE, newline="\r\n")
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
            content_after = (repo_root / "src/compute.cpp").read_bytes()
        self.assertEqual(changed, {"src/compute.cpp": {3, 4}})
        self.assertEqual(findings, [])
        self.assertEqual(content_after.count(b"\r\n"), FORMATTED_EDIT_SOURCE.count("\n"))

    def test_an_untracked_file_is_formatted_whole(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/fresh.cpp", UNBRACED_IF_SOURCE)
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
        self.assertEqual([(finding.path, finding.line, finding.rule) for finding in findings], [("src/fresh.cpp", 3, "format")])
        self.assertIn("if (value > 0) {", findings[0].message)

    def test_a_non_ascii_path_is_reported_under_its_own_name(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, NON_ASCII_PATH, BASE_SOURCE)
            run_git(repo_root, "add", "--all")
            run_git(repo_root, "commit", "--quiet", "-m", "non-ascii name")
            write_file(repo_root, NON_ASCII_PATH, UNBRACED_IF_SOURCE)
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
        self.assertEqual([(finding.path, finding.line, finding.rule) for finding in findings], [(NON_ASCII_PATH, 3, "format")])

    def test_staged_mode_formats_the_index_not_the_working_tree(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", FORMATTED_EDIT_SOURCE)
            run_git(repo_root, "add", "src/compute.cpp")
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            changed = staged_changes(repo_root)
            findings = format_check.format_findings(repo_root, None, True, changed)
        self.assertEqual(findings, [])


class FormatterMissingTest(unittest.TestCase):
    def test_a_missing_formatter_gives_one_advisory(self) -> None:
        with mock.patch.object(format_check, "formatter_command", return_value=None):
            findings = format_check.format_findings(Path("."), "HEAD", False, {"src/compute.cpp": {7, 3}})
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line, finding.rule), ("src/compute.cpp", 3, "clang-format-missing"))
        self.assertIs(finding.severity, Severity.ADVISORY)
        self.assertEqual(finding.guide_section, guide_section(1))

    def test_no_changes_need_no_formatter(self) -> None:
        with mock.patch.object(format_check, "formatter_command", return_value=None):
            self.assertEqual(format_check.format_findings(Path("."), "HEAD", False, {}), [])


class ParseFormatDiffTest(unittest.TestCase):
    def test_each_hunk_maps_to_the_first_line_it_rewrites(self) -> None:
        diff_text = (
            "diff --git a/src/compute.cpp b/src/compute.cpp\n"
            "--- a/src/compute.cpp\n"
            "+++ b/src/compute.cpp\n"
            "@@ -1,4 +1,6 @@\n"
            " int compute(int value)\n"
            " {\n"
            "-    if (value) return 1;\r\n"
            "+    if (value) {\r\n"
            "+        return 1;\r\n"
            "+    }\r\n"
            "     return value;\n"
            "@@ -20,0 +23,1 @@\n"
            "+}\n"
        )
        hunks = format_check.parse_format_diff(diff_text)
        self.assertEqual(
            [(hunk.path, hunk.line, hunk.added_lines) for hunk in hunks],
            [
                ("src/compute.cpp", 3, ["    if (value) {", "        return 1;", "    }"]),
                ("src/compute.cpp", 20, ["}"]),
            ],
        )


    def test_an_added_line_that_starts_with_plus_signs_is_content(self) -> None:
        diff_text = (
            "diff --git a/src/count.cpp b/src/count.cpp\n"
            "--- a/src/count.cpp\n"
            "+++ b/src/count.cpp\n"
            "@@ -4,1 +4,1 @@\n"
            "-++   counter;\n"
            "+++ counter;\n"
        )
        hunks = format_check.parse_format_diff(diff_text)
        self.assertEqual([(hunk.path, hunk.line, hunk.added_lines) for hunk in hunks], [("src/count.cpp", 4, ["++ counter;"])])


if __name__ == "__main__":
    unittest.main()
