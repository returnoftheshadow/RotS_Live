"""Which C++ lines a change adds or edits, so every check reports only on those lines.

A change is read from `git diff -U0`: with no context lines, every `+` line of a hunk is a new
or edited line. Line-ending-only edits, deletions and pure renames add no lines. The vendored
protocol files and non-C++ files are dropped.
"""

from __future__ import annotations

import os
import re
import subprocess
from pathlib import Path
from typing import Dict, List, Optional, Set

# Repository-relative path to the 1-based line numbers, in the new version of the file, that a
# change adds or edits. A file with no such lines has no entry.
ChangedLines = Dict[str, Set[int]]

# The file suffixes the linter checks.
C_PLUS_PLUS_SUFFIXES = (".cpp", ".h", ".hpp", ".cc")

# Vendored files that are never checked.
EXCLUDED_PATHS = ("src/protocol.cpp", "src/protocol.h")

# The environment variable that, when set and not empty, names the base to diff against.
BASE_ENVIRONMENT_VARIABLE = "ROTS_LINT_BASE"

# The integration branch whose merge-base with HEAD is the default base.
INTEGRATION_BRANCH = "origin/release-frodo"

# The diff options both change sets share. The prefixes are explicit so a user's
# diff.noprefix or diff.mnemonicPrefix setting cannot change the `+++ b/` header.
DIFF_OPTIONS = (
    "diff",
    "-U0",
    "--ignore-cr-at-eol",
    "--find-renames",
    "--no-color",
    "--no-ext-diff",
    "--src-prefix=a/",
    "--dst-prefix=b/",
)

# The prefix of the header line naming a file's new path in a diff.
NEW_FILE_HEADER = "+++ "

# The new path of a file the diff deletes.
DELETED_FILE_PATH = "/dev/null"

# The prefix git puts before a new path.
NEW_PATH_PREFIX = "b/"

# A hunk header; groups 1 and 2 are the old and groups 3 and 4 the new start and count. An
# omitted count means 1.
HUNK_HEADER = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")

# git's marker after a line that has no newline at the end of the file.
NO_NEWLINE_MARKER = "\\"


def _hunk_count(text: Optional[str]) -> int:
    """A hunk header's line count; an omitted count means one line."""
    return 1 if text is None else int(text)


def _new_path(header_line: str) -> Optional[str]:
    """The new path in a `+++ ` header line, or None for a deleted file."""
    # git ends the header with a tab when the path contains a space.
    path = header_line[len(NEW_FILE_HEADER):].rstrip("\t")
    if path == DELETED_FILE_PATH:
        return None
    if path.startswith(NEW_PATH_PREFIX):
        return path[len(NEW_PATH_PREFIX):]
    return path


def parse_zero_context_diff(diff_text: str) -> ChangedLines:
    """The new and edited lines of each file in a `git diff -U0` output.

    Deleted files, deletion-only hunks and pure renames contribute no lines. Hunk bodies are
    consumed by their header counts, so added content that begins with `++` is never read as a
    file header.
    """
    changed: ChangedLines = {}
    current_path: Optional[str] = None
    old_remaining = 0
    new_remaining = 0
    new_line_number = 0
    for line in diff_text.splitlines():
        if old_remaining > 0 or new_remaining > 0:
            if line.startswith("+"):
                if current_path is not None:
                    changed.setdefault(current_path, set()).add(new_line_number)
                new_line_number += 1
                new_remaining -= 1
            elif line.startswith("-"):
                old_remaining -= 1
            elif line.startswith(NO_NEWLINE_MARKER):
                pass
            else:
                # A context line, present only if the diff was not run with -U0.
                new_line_number += 1
                old_remaining -= 1
                new_remaining -= 1
            continue
        if line.startswith(NO_NEWLINE_MARKER):
            continue
        if line.startswith("diff --git "):
            current_path = None
            continue
        if line.startswith(NEW_FILE_HEADER):
            current_path = _new_path(line)
            continue
        hunk_match = HUNK_HEADER.match(line)
        if hunk_match is not None:
            old_remaining = _hunk_count(hunk_match.group(2))
            new_line_number = int(hunk_match.group(3))
            new_remaining = _hunk_count(hunk_match.group(4))
    return changed


def _run_git(repo_root: Path, arguments: List[str]) -> subprocess.CompletedProcess:
    """Runs git with arguments in repo_root and returns the finished process, whatever its exit.

    core.quotePath is off so paths with non-ASCII characters are written as they are.
    """
    return subprocess.run(
        ["git", "-c", "core.quotePath=false", *arguments], cwd=repo_root, check=False, capture_output=True, text=True
    )


def _git_output(repo_root: Path, arguments: List[str]) -> str:
    """The standard output of git with arguments in repo_root; raises RuntimeError if git fails."""
    process = _run_git(repo_root, arguments)
    if process.returncode != 0:
        raise RuntimeError(
            f"`git {' '.join(arguments)}` failed in {repo_root} with exit code {process.returncode}: "
            f"{process.stderr.strip()}"
        )
    return process.stdout


def _is_checked_path(path: str) -> bool:
    """Whether the linter checks path: a C++ file that is not vendored."""
    return path.endswith(C_PLUS_PLUS_SUFFIXES) and path not in EXCLUDED_PATHS


def _checked_only(changed: ChangedLines) -> ChangedLines:
    """changed without the files the linter does not check."""
    return {path: lines for path, lines in changed.items() if _is_checked_path(path)}


def _line_count(file_path: Path) -> int:
    """The number of lines in file_path; a last line without a newline still counts."""
    content = file_path.read_bytes()
    newline_count = content.count(b"\n")
    if content and not content.endswith(b"\n"):
        return newline_count + 1
    return newline_count


def default_base(repo_root: Path) -> Optional[str]:
    """The base to diff against: ROTS_LINT_BASE when set, else HEAD's merge-base with the integration branch.

    Returns None when neither resolves, such as in a clone without the integration branch.
    """
    base_from_environment = os.environ.get(BASE_ENVIRONMENT_VARIABLE, "")
    if base_from_environment:
        return base_from_environment
    process = _run_git(repo_root, ["merge-base", "HEAD", INTEGRATION_BRANCH])
    merge_base = process.stdout.strip()
    if process.returncode != 0 or not merge_base:
        return None
    return merge_base


def last_shared_commit(repo_root: Path) -> Optional[str]:
    """The newest commit on HEAD's own line of history that a remote-tracking branch already has.

    Everything after it exists only in this clone. Returns None when no commit is shared, such as
    in a clone without a remote.
    """
    unshared = _git_output(repo_root, ["rev-list", "--first-parent", "HEAD", "--not", "--remotes"]).split()
    if not unshared:
        return "HEAD"
    parent = _run_git(repo_root, ["rev-parse", "--verify", "--quiet", f"{unshared[-1]}^"])
    return parent.stdout.strip() or None


def own_changes(repo_root: Path, base: str) -> ChangedLines:
    """The lines working_tree_changes reports for base that no remote-tracking branch has either.

    A stale base, or a checkout of someone else's branch, makes other people's merged and pushed
    lines count as changed since base. Those lines are shared, so they are left out here.
    Raises RuntimeError if git fails.
    """
    changed = working_tree_changes(repo_root, base)
    shared = last_shared_commit(repo_root)
    if shared is None:
        return changed
    unshared = working_tree_changes(repo_root, shared)
    own: ChangedLines = {}
    for path, lines in changed.items():
        kept = lines & unshared.get(path, set())
        if kept:
            own[path] = kept
    return own


def working_tree_changes(repo_root: Path, base: str) -> ChangedLines:
    """The checked C++ lines the working tree adds or edits since base, plus every line of untracked C++ files.

    Raises RuntimeError if git fails, for example when base does not resolve.
    """
    diff_text = _git_output(repo_root, [*DIFF_OPTIONS, base, "--"])
    changed = parse_zero_context_diff(diff_text)
    untracked = _git_output(repo_root, ["ls-files", "--others", "--exclude-standard", "-z"])
    for path in untracked.split("\0"):
        if not path or not _is_checked_path(path):
            continue
        line_count = _line_count(repo_root / path)
        if line_count > 0:
            changed[path] = set(range(1, line_count + 1))
    return _checked_only(changed)


def staged_changes(repo_root: Path) -> ChangedLines:
    """The checked C++ lines the index adds or edits since HEAD; untracked files are not included.

    Raises RuntimeError if git fails.
    """
    diff_text = _git_output(repo_root, [*DIFF_OPTIONS, "--cached", "--"])
    return _checked_only(parse_zero_context_diff(diff_text))
