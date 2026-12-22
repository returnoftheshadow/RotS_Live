"""Tests for the changed-line filter: zero-context diff parsing, the base lookup and the git-backed change sets."""

from __future__ import annotations

import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Dict
from unittest import mock

from scripts.lint.changed_lines import (
    C_PLUS_PLUS_SUFFIXES,
    EXCLUDED_PATHS,
    default_base,
    own_changes,
    parse_zero_context_diff,
    staged_changes,
    working_tree_changes,
)

# A two-line edit in the middle of a long function that also adds a third line.
MID_HUNK_DIFF = """\
diff --git a/src/a.cpp b/src/a.cpp
index 1111111..2222222 100644
--- a/src/a.cpp
+++ b/src/a.cpp
@@ -40,2 +40,3 @@ void long_function()
-    old_one();
-    old_two();
+    new_one();
+    new_two();
+    new_three();
"""

# A hunk that only removes three lines.
DELETION_ONLY_DIFF = """\
diff --git a/src/a.cpp b/src/a.cpp
index 1111111..2222222 100644
--- a/src/a.cpp
+++ b/src/a.cpp
@@ -10,3 +9,0 @@ void f()
-    one();
-    two();
-    three();
"""

# A file moved without any change to its content.
PURE_RENAME_DIFF = """\
diff --git a/src/old_name.cpp b/src/new_name.cpp
similarity index 100%
rename from src/old_name.cpp
rename to src/new_name.cpp
"""

# A whole file deleted.
DELETED_FILE_DIFF = """\
diff --git a/src/gone.cpp b/src/gone.cpp
deleted file mode 100644
index 1111111..0000000
--- a/src/gone.cpp
+++ /dev/null
@@ -1,2 +0,0 @@
-int gone = 1;
-int also_gone = 2;
"""

# Two files: a renamed one with an edit, then one whose hunks omit their counts and whose
# last line lost its newline. Added content beginning with "++" must not be read as a header.
MIXED_DIFF = """\
diff --git a/src/old.cpp b/src/moved.cpp
similarity index 90%
rename from src/old.cpp
rename to src/moved.cpp
index 1111111..2222222 100644
--- a/src/old.cpp
+++ b/src/moved.cpp
@@ -5 +5 @@
-int value = 1;
+int value = 2;
diff --git a/src/b.h b/src/b.h
index 3333333..4444444 100644
--- a/src/b.h
+++ b/src/b.h
@@ -3 +3,2 @@
-int counter;
++++counter;
+int other;
@@ -20 +21 @@
-}
\\ No newline at end of file
+}
\\ No newline at end of file
"""


def run_git(repo_root: Path, *arguments: str) -> None:
    """Runs one git command in repo_root and fails the test when it fails."""
    subprocess.run(["git", *arguments], cwd=repo_root, check=True, capture_output=True, text=True)


def write_file(repo_root: Path, relative_path: str, text: str, newline: str = "\n") -> None:
    """Writes text to relative_path under repo_root with the given line ending, creating its folders."""
    target = repo_root / relative_path
    target.parent.mkdir(parents=True, exist_ok=True)
    with open(target, "w", encoding="utf-8", newline=newline) as stream:
        stream.write(text)


def make_repository(repo_root: Path, files: Dict[str, str]) -> None:
    """Creates a git repository in repo_root whose one commit holds files."""
    run_git(repo_root, "init", "--quiet")
    run_git(repo_root, "config", "user.name", "Lint Test")
    run_git(repo_root, "config", "user.email", "lint-test@example.org")
    run_git(repo_root, "config", "core.autocrlf", "false")
    for relative_path, text in files.items():
        write_file(repo_root, relative_path, text)
    run_git(repo_root, "add", "--all")
    run_git(repo_root, "commit", "--quiet", "-m", "initial")


class ParseZeroContextDiffTest(unittest.TestCase):
    def test_a_hunk_in_the_middle_reports_only_its_new_lines(self) -> None:
        self.assertEqual(parse_zero_context_diff(MID_HUNK_DIFF), {"src/a.cpp": {40, 41, 42}})

    def test_a_deletion_only_hunk_adds_no_lines(self) -> None:
        self.assertEqual(parse_zero_context_diff(DELETION_ONLY_DIFF).get("src/a.cpp", set()), set())

    def test_a_pure_rename_has_no_changed_lines(self) -> None:
        changed = parse_zero_context_diff(PURE_RENAME_DIFF)

        self.assertEqual(changed.get("src/new_name.cpp", set()), set())
        self.assertEqual(changed.get("src/old_name.cpp", set()), set())

    def test_a_deleted_file_has_no_changed_lines(self) -> None:
        self.assertEqual(parse_zero_context_diff(DELETED_FILE_DIFF), {})

    def test_renames_omitted_counts_and_missing_newlines(self) -> None:
        self.assertEqual(
            parse_zero_context_diff(MIXED_DIFF),
            {"src/moved.cpp": {5}, "src/b.h": {3, 4, 21}},
        )

    def test_an_empty_diff_has_no_changes(self) -> None:
        self.assertEqual(parse_zero_context_diff(""), {})


class DefaultBaseTest(unittest.TestCase):
    def test_default_base_prefers_the_environment_variable(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\n"})
            with mock.patch.dict(os.environ, {"ROTS_LINT_BASE": "some-base-ref"}):
                self.assertEqual(default_base(repo_root), "some-base-ref")

    def test_default_base_is_none_without_origin(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\n"})
            with mock.patch.dict(os.environ, {}):
                os.environ.pop("ROTS_LINT_BASE", None)
                self.assertIsNone(default_base(repo_root))

    def test_default_base_is_the_merge_base_with_the_integration_branch(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\n"})
            run_git(repo_root, "update-ref", "refs/remotes/origin/release-frodo", "HEAD")
            expected = subprocess.run(
                ["git", "rev-parse", "HEAD"], cwd=repo_root, check=True, capture_output=True, text=True
            ).stdout.strip()
            write_file(repo_root, "src/a.cpp", "int a;\nint b;\n")
            run_git(repo_root, "commit", "--quiet", "--all", "-m", "second")
            with mock.patch.dict(os.environ, {}):
                os.environ.pop("ROTS_LINT_BASE", None)
                self.assertEqual(default_base(repo_root), expected)


class OwnChangesTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        # A clone whose integration branch ref stays at the first commit, tagged "stale".
        self.repo_root = Path(folder.name)
        make_repository(self.repo_root, {"src/a.cpp": "int a;\n"})
        run_git(self.repo_root, "tag", "stale")

    def commit(self, content: str, pushed: bool) -> None:
        """Commits content as src/a.cpp, and gives it to a remote-tracking branch when pushed."""
        write_file(self.repo_root, "src/a.cpp", content)
        run_git(self.repo_root, "commit", "--quiet", "--all", "-m", "change")
        if pushed:
            run_git(self.repo_root, "update-ref", "refs/remotes/origin/topic", "HEAD")

    def test_pushed_lines_are_not_the_agents_even_with_a_stale_base(self) -> None:
        self.commit("int a;\nint merged;\n", pushed=True)
        self.assertEqual(working_tree_changes(self.repo_root, "stale"), {"src/a.cpp": {2}})
        self.assertEqual(own_changes(self.repo_root, "stale"), {})

    def test_uncommitted_and_unpushed_lines_are_the_agents(self) -> None:
        self.commit("int a;\nint merged;\n", pushed=True)
        self.commit("int a;\nint merged;\nint committed;\n", pushed=False)
        write_file(self.repo_root, "src/a.cpp", "int a;\nint merged;\nint committed;\nint edited;\n")
        write_file(self.repo_root, "src/new.cpp", "int fresh;\n")
        self.assertEqual(own_changes(self.repo_root, "stale"), {"src/a.cpp": {3, 4}, "src/new.cpp": {1}})

    def test_lines_an_unpushed_merge_brings_from_the_base_are_not_the_agents(self) -> None:
        self.commit("int a;\nint own;\n", pushed=False)
        run_git(self.repo_root, "branch", "mine")
        run_git(self.repo_root, "checkout", "--quiet", "-b", "integration", "stale")
        write_file(self.repo_root, "src/b.cpp", "int from_integration;\n")
        run_git(self.repo_root, "add", "src/b.cpp")
        run_git(self.repo_root, "commit", "--quiet", "-m", "integration change")
        run_git(self.repo_root, "update-ref", "refs/remotes/origin/release-frodo", "HEAD")
        run_git(self.repo_root, "checkout", "--quiet", "mine")
        run_git(self.repo_root, "merge", "--quiet", "--no-edit", "integration")
        with mock.patch.dict(os.environ, {}):
            os.environ.pop("ROTS_LINT_BASE", None)
            base = default_base(self.repo_root)
        self.assertEqual(own_changes(self.repo_root, base), {"src/a.cpp": {2}})

    def test_a_clone_without_a_remote_keeps_every_change(self) -> None:
        self.commit("int a;\nint local;\n", pushed=False)
        self.assertEqual(own_changes(self.repo_root, "stale"), {"src/a.cpp": {2}})


class WorkingTreeChangesTest(unittest.TestCase):
    def test_a_line_ending_only_change_is_not_a_change(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\nint b;\nint c;\n"})
            write_file(repo_root, "src/a.cpp", "int a;\nint b;\nint c;\n", newline="\r\n")

            self.assertEqual(working_tree_changes(repo_root, "HEAD"), {})

    def test_an_edit_reports_only_its_lines(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\nint b;\nint c;\nint d;\n"})
            write_file(repo_root, "src/a.cpp", "int a;\nint changed;\nint c;\nint d;\nint added;\n")

            self.assertEqual(working_tree_changes(repo_root, "HEAD"), {"src/a.cpp": {2, 5}})

    def test_untracked_cpp_files_count_every_line(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\n"})
            write_file(repo_root, "src/new.h", "#pragma once\nint x;\nint y;")
            write_file(repo_root, "src/empty.cpp", "")

            changed = working_tree_changes(repo_root, "HEAD")

            self.assertEqual(changed.get("src/new.h"), {1, 2, 3})
            self.assertEqual(changed.get("src/empty.cpp", set()), set())

    def test_a_pure_rename_in_a_repository_has_no_changed_lines(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/old_name.cpp": "int a;\nint b;\nint c;\n"})
            run_git(repo_root, "mv", "src/old_name.cpp", "src/new_name.cpp")

            self.assertEqual(working_tree_changes(repo_root, "HEAD"), {})

    def test_the_protocol_files_and_non_cpp_files_are_dropped(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(
                repo_root,
                {
                    "src/protocol.cpp": "int p;\n",
                    "src/protocol.h": "int q;\n",
                    "src/notes.txt": "text\n",
                    "src/kept.cc": "int k;\n",
                },
            )
            for relative_path in ("src/protocol.cpp", "src/protocol.h", "src/notes.txt", "src/kept.cc"):
                write_file(repo_root, relative_path, "changed\n")
            write_file(repo_root, "src/script.py", "print()\n")
            write_file(repo_root, "src/extra.hpp", "int e;\n")

            changed = working_tree_changes(repo_root, "HEAD")

            self.assertEqual(changed, {"src/kept.cc": {1}, "src/extra.hpp": {1}})
            for excluded in EXCLUDED_PATHS:
                self.assertNotIn(excluded, changed)
            for path in changed:
                self.assertTrue(path.endswith(C_PLUS_PLUS_SUFFIXES), path)

    def test_an_unknown_base_raises_a_clear_error(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\n"})

            with self.assertRaisesRegex(RuntimeError, "git diff"):
                working_tree_changes(repo_root, "no-such-base")


class StagedChangesTest(unittest.TestCase):
    def test_staged_changes_report_the_index_and_ignore_untracked_files(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            repo_root = Path(folder)
            make_repository(repo_root, {"src/a.cpp": "int a;\nint b;\n"})
            write_file(repo_root, "src/a.cpp", "int a;\nint staged;\n")
            run_git(repo_root, "add", "src/a.cpp")
            write_file(repo_root, "src/a.cpp", "int unstaged;\nint staged;\n")
            write_file(repo_root, "src/untracked.cpp", "int u;\n")

            self.assertEqual(staged_changes(repo_root), {"src/a.cpp": {2}})


if __name__ == "__main__":
    unittest.main()
