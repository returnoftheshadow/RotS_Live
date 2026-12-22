"""Tests for the deep tier: clang-tidy's diagnostics on changed lines become advisory findings."""

from __future__ import annotations

import contextlib
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import List
from unittest import mock

from scripts.lint import tidy_check
from scripts.lint.findings import Severity, guide_section

# One short-name warning in a repository-relative file, with the source excerpt clang-tidy prints.
SHORT_NAME_OUTPUT = """\
src/x.cpp:12:5: warning: variable name 'ab' is too short, expected at least 3 characters [readability-identifier-length]
   12 |     int ab = 0;
      |         ^
"""

# A use-after-move warning followed by the note that points at the move.
WARNING_WITH_NOTE_OUTPUT = """\
src/x.cpp:20:9: warning: 'names' used after it was moved [bugprone-use-after-move]
   20 |         names.clear();
      |         ^
src/x.cpp:18:16: note: move occurred here
   18 |     consume(std::move(names));
      |             ^
"""

# A POSIX-header warning and a short-name warning in a file that owns platform code.
POSIX_EXEMPT_OUTPUT = """\
src/comm.cpp:3:1: warning: system include unistd.h not allowed [portability-restrict-system-includes]
src/comm.cpp:40:9: warning: variable name 'fd' is too short, expected at least 3 characters [readability-identifier-length]
"""

# The short-name diagnostic clang-tidy prints when run from the repository.
SHORT_NAME_DIAGNOSTIC = (
    "{path}:{line}:9: warning: variable name 'ab' is too short, expected at least 3 characters "
    "[readability-identifier-length]\n"
)


def make_build_folder(folder: Path, with_database: bool) -> Path:
    """A build folder under folder, holding an empty compile_commands.json when with_database is set."""
    build_dir = folder / "build"
    build_dir.mkdir()
    if with_database:
        (build_dir / tidy_check.COMPILE_DATABASE).write_text("[]\n")
    return build_dir


def finished_process(stdout: str, returncode: int = 0) -> subprocess.CompletedProcess:
    """A finished clang-tidy process that printed stdout."""
    return subprocess.CompletedProcess(args=["clang-tidy"], returncode=returncode, stdout=stdout, stderr="")


class ParseTidyOutputTest(unittest.TestCase):
    def test_a_tidy_warning_becomes_an_advisory_finding(self) -> None:
        findings = tidy_check.parse_tidy_output(SHORT_NAME_OUTPUT)
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line), ("src/x.cpp", 12))
        self.assertEqual(finding.rule, "tidy:readability-identifier-length")
        self.assertIs(finding.severity, Severity.ADVISORY)
        self.assertEqual(finding.guide_section, guide_section(2))
        self.assertIn("variable name 'ab' is too short", finding.message)
        self.assertNotIn("[readability-identifier-length]", finding.message)

    def test_notes_are_folded_into_their_warning(self) -> None:
        findings = tidy_check.parse_tidy_output(WARNING_WITH_NOTE_OUTPUT)
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line, finding.rule), ("src/x.cpp", 20, "tidy:bugprone-use-after-move"))
        self.assertIn("move occurred here", finding.message)
        self.assertIn("src/x.cpp:18", finding.message)
        self.assertEqual(finding.guide_section, guide_section(5))

    def test_findings_in_posix_exempt_files_are_dropped(self) -> None:
        findings = tidy_check.parse_tidy_output(POSIX_EXEMPT_OUTPUT)
        self.assertEqual([finding.rule for finding in findings], ["tidy:readability-identifier-length"])

    def test_a_posix_header_outside_the_exempt_files_is_reported(self) -> None:
        findings = tidy_check.parse_tidy_output(POSIX_EXEMPT_OUTPUT.replace("src/comm.cpp", "src/db.cpp"))
        self.assertEqual(
            [finding.rule for finding in findings],
            ["tidy:portability-restrict-system-includes", "tidy:readability-identifier-length"],
        )
        self.assertEqual(findings[0].guide_section, guide_section(3))

    def test_each_check_family_cites_its_guide_section(self) -> None:
        expected_sections = {
            "readability-braces-around-statements": 1,
            "readability-identifier-naming": 2,
            "modernize-use-nullptr": 3,
            "cppcoreguidelines-no-malloc": 4,
            "performance-unnecessary-copy-initialization": 5,
            "cert-err34-c": 7,
            "readability-function-size": 8,
            "clang-diagnostic-error": 14,
        }
        for check, section in expected_sections.items():
            with self.subTest(check=check):
                findings = tidy_check.parse_tidy_output(f"src/x.cpp:1:1: warning: message [{check}]\n")
                self.assertEqual(findings[0].guide_section, guide_section(section))

    def test_an_aliased_check_takes_its_first_name(self) -> None:
        findings = tidy_check.parse_tidy_output(
            "src/x.cpp:7:3: warning: 'atoi' used [cert-err34-c,bugprone-unsafe-functions]\n"
        )
        self.assertEqual(findings[0].rule, "tidy:cert-err34-c")

    def test_absolute_paths_become_repository_relative(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            output = SHORT_NAME_DIAGNOSTIC.format(path=repo_root / "src" / "x.cpp", line=4)
            findings = tidy_check.parse_tidy_output(output, repo_root)
        self.assertEqual([(finding.path, finding.line) for finding in findings], [("src/x.cpp", 4)])

    def test_findings_outside_the_repository_are_dropped(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            output = SHORT_NAME_DIAGNOSTIC.format(path="/usr/include/stdio.h", line=4)
            findings = tidy_check.parse_tidy_output(output, Path(folder))
        self.assertEqual(findings, [])


class LineFilterTest(unittest.TestCase):
    def test_contiguous_changed_lines_become_one_range(self) -> None:
        self.assertEqual(tidy_check.line_ranges({7, 3, 4, 5, 9, 10}), [[3, 5], [7, 7], [9, 10]])

    def test_the_filter_names_every_changed_file_by_absolute_path(self) -> None:
        repo_root = Path("/repo")
        changed = {"src/x.cpp": {2, 3}, "src/x.h": {8}}
        entries = json.loads(tidy_check.line_filter(repo_root, changed))
        self.assertEqual(
            entries,
            [
                {"name": str(repo_root / "src" / "x.cpp"), "lines": [[2, 3]]},
                {"name": str(repo_root / "src" / "x.h"), "lines": [[8, 8]]},
            ],
        )


class TidyFindingsTest(unittest.TestCase):
    def test_missing_compile_database_gives_one_advisory(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            build_dir = make_build_folder(Path(folder), with_database=False)
            with mock.patch.object(tidy_check, "tidy_binary", return_value="clang-tidy"):
                with mock.patch.object(tidy_check.subprocess, "run") as run:
                    findings = tidy_check.tidy_findings(Path(folder), build_dir, {"src/x.cpp": {9, 4}})
        run.assert_not_called()
        self.assertEqual(len(findings), 1)
        finding = findings[0]
        self.assertEqual((finding.path, finding.line, finding.rule), ("src/x.cpp", 4, "compile-database-missing"))
        self.assertIs(finding.severity, Severity.ADVISORY)
        self.assertEqual(finding.guide_section, guide_section(14))
        self.assertIn(str(build_dir), finding.message)

    def test_missing_clang_tidy_gives_one_advisory(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            build_dir = make_build_folder(Path(folder), with_database=True)
            with mock.patch.object(tidy_check, "tidy_binary", return_value=None):
                findings = tidy_check.tidy_findings(Path(folder), build_dir, {"src/x.cpp": {4}})
        self.assertEqual([finding.rule for finding in findings], ["clang-tidy-missing"])
        self.assertIs(findings[0].severity, Severity.ADVISORY)
        self.assertEqual(findings[0].guide_section, guide_section(14))

    def test_no_changes_give_no_findings(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            build_dir = make_build_folder(Path(folder), with_database=False)
            with mock.patch.object(tidy_check, "tidy_binary", return_value=None):
                self.assertEqual(tidy_check.tidy_findings(Path(folder), build_dir, {}), [])

    def test_clang_tidy_runs_once_per_changed_source_and_reports_only_changed_lines(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            build_dir = make_build_folder(repo_root, with_database=True)
            (repo_root / "src").mkdir()
            for name in ("a.cpp", "b.cpp", "shared.h"):
                (repo_root / "src" / name).write_text("int value = 0;\n")
            changed = {"src/a.cpp": {4}, "src/b.cpp": {6}, "src/shared.h": {2}}
            shared_header = repo_root / "src" / "shared.h"
            outputs = {
                str(repo_root / "src" / "a.cpp"): SHORT_NAME_DIAGNOSTIC.format(path=repo_root / "src" / "a.cpp", line=4)
                + SHORT_NAME_DIAGNOSTIC.format(path=repo_root / "src" / "a.cpp", line=5)
                + SHORT_NAME_DIAGNOSTIC.format(path=shared_header, line=2),
                str(repo_root / "src" / "b.cpp"): SHORT_NAME_DIAGNOSTIC.format(path=shared_header, line=2),
            }
            commands: List[List[str]] = []

            def fake_run(command: List[str], **keywords: object) -> subprocess.CompletedProcess:
                commands.append(command)
                return finished_process(outputs[command[-1]], returncode=1)

            with mock.patch.object(tidy_check, "tidy_binary", return_value="clang-tidy"):
                with mock.patch.object(tidy_check.subprocess, "run", side_effect=fake_run):
                    findings = tidy_check.tidy_findings(repo_root, build_dir, changed)
        self.assertEqual([command[-1] for command in commands], sorted(outputs))
        first_command = commands[0]
        self.assertEqual(first_command[:4], ["clang-tidy", "-p", str(build_dir), "--quiet"])
        line_filter_argument = next(argument for argument in first_command if argument.startswith("--line-filter="))
        filtered_names = [entry["name"] for entry in json.loads(line_filter_argument[len("--line-filter="):])]
        self.assertIn(str(shared_header), filtered_names)
        self.assertEqual(
            sorted((finding.path, finding.line) for finding in findings), [("src/a.cpp", 4), ("src/shared.h", 2)]
        )

    def test_a_failing_source_gives_one_advisory_and_keeps_the_other_findings(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            build_dir = make_build_folder(repo_root, with_database=True)
            (repo_root / "src").mkdir()
            for name in ("a.cpp", "b.cpp"):
                (repo_root / "src" / name).write_text("int value = 0;\n")
            changed = {"src/a.cpp": {7, 3}, "src/b.cpp": {4}}
            processes = {
                str(repo_root / "src" / "a.cpp"): subprocess.CompletedProcess(
                    args=["clang-tidy"], returncode=1, stdout="", stderr="bad config\nmore detail"
                ),
                str(repo_root / "src" / "b.cpp"): finished_process(
                    SHORT_NAME_DIAGNOSTIC.format(path=repo_root / "src" / "b.cpp", line=4)
                ),
            }
            captured_error = io.StringIO()
            with mock.patch.object(tidy_check, "tidy_binary", return_value="clang-tidy"):
                with mock.patch.object(
                    tidy_check.subprocess, "run", side_effect=lambda command, **keywords: processes[command[-1]]
                ):
                    with contextlib.redirect_stderr(captured_error):
                        findings = tidy_check.tidy_findings(repo_root, build_dir, changed)
        self.assertIn("more detail", captured_error.getvalue())
        self.assertEqual(
            [(finding.path, finding.line, finding.rule) for finding in findings],
            [("src/a.cpp", 3, "deep-tier-failed"), ("src/b.cpp", 4, "tidy:readability-identifier-length")],
        )
        failure = findings[0]
        self.assertIs(failure.severity, Severity.ADVISORY)
        self.assertEqual(failure.guide_section, guide_section(14))
        self.assertIn("src/a.cpp", failure.message)
        self.assertIn("bad config", failure.message)

    def test_distinct_diagnostics_of_one_rule_on_one_line_are_both_kept(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            build_dir = make_build_folder(repo_root, with_database=True)
            (repo_root / "src").mkdir()
            source = repo_root / "src" / "a.cpp"
            source.write_text("int ab = 0, cd = 0;\n")
            output = SHORT_NAME_DIAGNOSTIC.format(path=source, line=1) + SHORT_NAME_DIAGNOSTIC.format(
                path=source, line=1
            ).replace("'ab'", "'cd'")
            with mock.patch.object(tidy_check, "tidy_binary", return_value="clang-tidy"):
                with mock.patch.object(tidy_check.subprocess, "run", return_value=finished_process(output)):
                    findings = tidy_check.tidy_findings(repo_root, build_dir, {"src/a.cpp": {1}})
        self.assertEqual(len(findings), 2)
        self.assertIn("'ab'", findings[0].message)
        self.assertIn("'cd'", findings[1].message)


if __name__ == "__main__":
    unittest.main()
