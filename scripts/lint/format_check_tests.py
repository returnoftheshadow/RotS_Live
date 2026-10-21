"""Tests for the format check: clang-format's rewrites of changed lines become blocking findings."""

from __future__ import annotations

import os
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

# BASE_SOURCE with two unbraced ifs, on lines 3 and 6, close enough that diff context would
# join their rewrites into one hunk.
TWO_REWRITES_SOURCE = (
    "int compute(int value)\n{\n    if (value > 0) return value;\n    int doubled = value * 2;\n"
    "    int tripled = value * 3;\n    if (doubled > tripled) return doubled;\n    return tripled;\n}\n"
)

# A source path git quotes in diff headers unless core.quotePath is off.
NON_ASCII_PATH = "src/na\u00efve.cpp"

# Whether git clang-format can run here; the git-backed tests need it.
FORMATTER_AVAILABLE = format_check.formatter_command() is not None

# Whether Homebrew LLVM's git-clang-format and a clang-format are both here, so the fallback
# that runs git-clang-format directly can be tested for real.
HOMEBREW_FALLBACK_AVAILABLE = format_check.HOMEBREW_GIT_CLANG_FORMAT.is_file() and format_check.formatter_binary() is not None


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

    def test_nearby_rewrites_are_separate_findings(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", TWO_REWRITES_SOURCE)
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
        self.assertEqual([finding.line for finding in findings], [3, 6])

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


class FormatterCommandTest(unittest.TestCase):
    def test_git_clang_format_is_preferred_when_git_finds_it(self) -> None:
        with mock.patch.object(format_check, "_git_clang_format_installed", return_value=True), mock.patch.object(
            format_check, "formatter_binary", return_value="/usr/bin/clang-format"
        ):
            command = format_check.formatter_command()
        self.assertEqual(command, ["git", "clang-format", "--binary", "/usr/bin/clang-format"])

    def test_homebrew_git_clang_format_runs_directly_when_git_cannot_find_one(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            homebrew_script = Path(folder) / "git-clang-format"
            homebrew_script.write_text("", encoding="utf-8")
            with mock.patch.object(format_check, "_git_clang_format_installed", return_value=False), mock.patch.object(
                format_check, "HOMEBREW_GIT_CLANG_FORMAT", homebrew_script
            ), mock.patch.object(format_check, "formatter_binary", return_value="/usr/bin/clang-format"):
                command = format_check.formatter_command()
        self.assertEqual(command, [str(homebrew_script), "--binary", "/usr/bin/clang-format"])

    def test_no_git_clang_format_anywhere_is_missing(self) -> None:
        with mock.patch.object(format_check, "_git_clang_format_installed", return_value=False), mock.patch.object(
            format_check, "HOMEBREW_GIT_CLANG_FORMAT", Path("/nonexistent/git-clang-format")
        ):
            self.assertIsNone(format_check.formatter_command())

    def test_the_missing_hint_names_each_platforms_package(self) -> None:
        self.assertIn("brew install clang-format", format_check.FORMATTER_MISSING_MESSAGE)
        self.assertIn("apt install clang-format", format_check.FORMATTER_MISSING_MESSAGE)

    def test_the_git_settings_follow_any_the_environment_already_passes(self) -> None:
        inherited = {"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "user.name", "GIT_CONFIG_VALUE_0": "Tester"}
        with mock.patch.dict(os.environ, inherited):
            environment = format_check.formatter_environment()
        self.assertEqual(environment["GIT_CONFIG_COUNT"], "3")
        self.assertEqual((environment["GIT_CONFIG_KEY_0"], environment["GIT_CONFIG_VALUE_0"]), ("user.name", "Tester"))
        self.assertEqual((environment["GIT_CONFIG_KEY_1"], environment["GIT_CONFIG_VALUE_1"]), ("diff.context", "0"))
        self.assertEqual((environment["GIT_CONFIG_KEY_2"], environment["GIT_CONFIG_VALUE_2"]), ("core.quotePath", "false"))


@unittest.skipUnless(HOMEBREW_FALLBACK_AVAILABLE, "Homebrew LLVM's git-clang-format is not installed")
class HomebrewFallbackTest(unittest.TestCase):
    def setUp(self) -> None:
        fallback = mock.patch.object(format_check, "_git_clang_format_installed", return_value=False)
        fallback.start()
        self.addCleanup(fallback.stop)

    def test_the_fallback_reports_an_unbraced_if(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", UNBRACED_IF_SOURCE)
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
        self.assertEqual([(finding.path, finding.line, finding.rule) for finding in findings], [("src/compute.cpp", 3, "format")])
        self.assertIn("if (value > 0) {", findings[0].message)

    def test_the_fallback_keeps_nearby_rewrites_separate(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_formatted_repository(repo_root)
            write_file(repo_root, "src/compute.cpp", TWO_REWRITES_SOURCE)
            changed = working_tree_changes(repo_root, "HEAD")
            findings = format_check.format_findings(repo_root, "HEAD", False, changed)
        self.assertEqual([finding.line for finding in findings], [3, 6])

    def test_the_fallback_keeps_a_non_ascii_path_unquoted(self) -> None:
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
