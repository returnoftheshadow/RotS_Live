"""The format check: each place clang-format would rewrite a changed line is one blocking finding.

`git clang-format --diff` formats only the lines a change touches, using the repository's
.clang-format, and prints what it would write as a diff of the checked file against its
formatted version. git does not track an untracked file, so a new file not yet added is
formatted whole with clang-format and diffed here instead. Each hunk whose first rewritten line
is a changed line becomes one finding quoting the formatted text.
"""

from __future__ import annotations

import difflib
import os
import shutil
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional

from scripts.lint.changed_lines import HUNK_HEADER, NEW_FILE_HEADER, NEW_PATH_PREFIX, ChangedLines
from scripts.lint.findings import Finding, Severity, guide_section

# The style-reference section every format finding cites.
FORMATTING_SECTION = 1

# The rule id of a place clang-format would rewrite a changed line.
FORMAT_RULE = "format"

# Where Homebrew's LLVM keeps clang-format on a Mac, used when PATH has none.
HOMEBREW_CLANG_FORMAT = Path("/opt/homebrew/opt/llvm/bin/clang-format")

# Where Homebrew's LLVM keeps git-clang-format, run directly when git finds none on PATH.
HOMEBREW_GIT_CLANG_FORMAT = Path("/opt/homebrew/opt/llvm/bin/git-clang-format")

# The most formatted lines a finding quotes.
MAX_QUOTED_LINES = 6

# The context lines around each hunk. None, so separate rewrites a few lines apart stay separate
# hunks and each is reported on its own line.
CONTEXT_LINES = 0

# The git settings the formatter's diff is written with: CONTEXT_LINES, and core.quotePath off
# so non-ASCII paths stay unquoted in the file headers. They go through the environment, not
# `git -c`, so they also reach the git commands a directly run git-clang-format starts.
FORMATTER_GIT_SETTINGS = (("diff.context", str(CONTEXT_LINES)), ("core.quotePath", "false"))

# What a missing formatter reports, and how to install it.
FORMATTER_MISSING_MESSAGE = (
    "git clang-format is not installed, so formatting was not checked; install clang-format 18 or later "
    "(macOS: brew install clang-format; Linux: apt install clang-format)"
)

# What a hunk that only removes lines reports, since it has no formatted text to quote.
REMOVED_LINES_MESSAGE = "clang-format removes these lines"


@dataclass(frozen=True)
class FormatHunk:
    """One rewrite clang-format would make."""

    # The file's repository-relative path.
    path: str
    # The 1-based line, in the checked file, of the first line the hunk rewrites; for a hunk
    # that only inserts lines, the line they follow.
    line: int
    # The formatted lines the hunk writes, without their line endings.
    added_lines: List[str]


def formatter_binary() -> Optional[str]:
    """The clang-format to run: the one on PATH, else Homebrew LLVM's, which macOS keeps off PATH; None without either."""
    binary = shutil.which("clang-format")
    if binary is None and HOMEBREW_CLANG_FORMAT.is_file():
        binary = str(HOMEBREW_CLANG_FORMAT)
    return binary


def _git_clang_format_installed() -> bool:
    """Whether git finds a git-clang-format, which answers `git clang-format -h`."""
    return subprocess.run(["git", "clang-format", "-h"], check=False, capture_output=True).returncode == 0


def formatter_command() -> Optional[List[str]]:
    """The `git clang-format --binary <clang-format>` command prefix; None when either tool is missing.

    It is `git clang-format` when git finds one, else Homebrew LLVM's git-clang-format run
    directly; the binary comes from formatter_binary. Run it with formatter_environment.
    """
    if _git_clang_format_installed():
        git_clang_format = ["git", "clang-format"]
    elif HOMEBREW_GIT_CLANG_FORMAT.is_file():
        git_clang_format = [str(HOMEBREW_GIT_CLANG_FORMAT)]
    else:
        return None
    binary = formatter_binary()
    if binary is None:
        return None
    return [*git_clang_format, "--binary", binary]


def formatter_environment() -> Dict[str, str]:
    """This process's environment with FORMATTER_GIT_SETTINGS added after any git settings it already passes."""
    environment = dict(os.environ)
    try:
        setting_count = int(environment.get("GIT_CONFIG_COUNT", "0"))
    except ValueError:
        setting_count = 0
    for key, value in FORMATTER_GIT_SETTINGS:
        environment[f"GIT_CONFIG_KEY_{setting_count}"] = key
        environment[f"GIT_CONFIG_VALUE_{setting_count}"] = value
        setting_count += 1
    environment["GIT_CONFIG_COUNT"] = str(setting_count)
    return environment


def _lf_lines(text: str) -> List[str]:
    """text split on LF only, each line without a trailing CR, so CRLF and LF files read alike."""
    return [line[:-1] if line.endswith("\r") else line for line in text.split("\n")]


def parse_format_diff(diff_text: str) -> List[FormatHunk]:
    """The hunks of a `git clang-format --diff` output, in order.

    Hunk bodies are consumed by their header counts, so a formatted line that begins with `++`
    is never read as a file header.
    """
    hunks: List[FormatHunk] = []
    current_path: Optional[str] = None
    old_remaining = 0
    new_remaining = 0
    last_old_line = 0
    first_line: Optional[int] = None
    added_lines: List[str] = []

    def finish_hunk() -> None:
        if current_path is not None and first_line is not None:
            hunks.append(FormatHunk(path=current_path, line=first_line, added_lines=list(added_lines)))

    for line in _lf_lines(diff_text):
        if old_remaining > 0 or new_remaining > 0:
            if line.startswith("+"):
                if first_line is None:
                    first_line = max(1, last_old_line)
                added_lines.append(line[1:])
                new_remaining -= 1
            elif line.startswith("-"):
                last_old_line += 1
                if first_line is None:
                    first_line = last_old_line
                old_remaining -= 1
            elif line.startswith(" "):
                last_old_line += 1
                old_remaining -= 1
                new_remaining -= 1
            if old_remaining <= 0 and new_remaining <= 0:
                finish_hunk()
            continue
        if line.startswith("diff --git "):
            current_path = None
        elif line.startswith(NEW_FILE_HEADER):
            path = line[len(NEW_FILE_HEADER):].rstrip("\t")
            current_path = path[len(NEW_PATH_PREFIX):] if path.startswith(NEW_PATH_PREFIX) else path
        else:
            hunk_match = HUNK_HEADER.match(line)
            if hunk_match is None:
                continue
            old_start = int(hunk_match.group(1))
            old_remaining = 1 if hunk_match.group(2) is None else int(hunk_match.group(2))
            new_remaining = 1 if hunk_match.group(4) is None else int(hunk_match.group(4))
            # A hunk with no old lines inserts after old_start; any other begins at it.
            last_old_line = old_start if old_remaining == 0 else old_start - 1
            first_line = None
            added_lines = []
    return hunks


def _hunk_message(hunk: FormatHunk) -> str:
    """The formatted lines a hunk writes, at most MAX_QUOTED_LINES of them."""
    if not hunk.added_lines:
        return REMOVED_LINES_MESSAGE
    return "\n".join(hunk.added_lines[:MAX_QUOTED_LINES])


def _untracked_paths(repo_root: Path, paths: List[str]) -> List[str]:
    """The paths, of those given, that git does not track and does not ignore."""
    process = subprocess.run(
        ["git", "-c", "core.quotePath=false", "ls-files", "--others", "--exclude-standard", "-z", "--", *paths],
        cwd=repo_root,
        check=False,
        capture_output=True,
    )
    return [path for path in process.stdout.decode("utf-8", errors="replace").split("\0") if path]


def _whole_file_diff(repo_root: Path, binary: str, path: str) -> str:
    """A git-style diff of path against clang-format's formatting of the whole file; empty when it is formatted.

    Raises RuntimeError if clang-format fails.
    """
    process = subprocess.run([binary, path], cwd=repo_root, check=False, capture_output=True)
    if process.returncode != 0:
        raise RuntimeError(
            f"`{binary} {path}` failed in {repo_root} with exit code {process.returncode}: "
            f"{process.stderr.decode('utf-8', errors='replace').strip()}"
        )
    original = _lf_lines((repo_root / path).read_bytes().decode("utf-8", errors="replace"))
    formatted = _lf_lines(process.stdout.decode("utf-8", errors="replace"))
    diff_lines = list(
        difflib.unified_diff(original, formatted, f"a/{path}", f"{NEW_PATH_PREFIX}{path}", n=CONTEXT_LINES, lineterm="")
    )
    if not diff_lines:
        return ""
    return "\n".join([f"diff --git a/{path} b/{path}", *diff_lines])


def _formatter_diff(repo_root: Path, command: List[str], base: Optional[str], staged: bool, paths: List[str]) -> str:
    """What clang-format would rewrite in paths, as one diff; raises RuntimeError if a formatter fails."""
    git_command = list(command)
    git_paths = paths
    whole_file_diffs: List[str] = []
    if staged:
        git_command += ["--staged", "--diff"]
    else:
        if base is None:
            raise ValueError("format_findings needs a base unless staged is set")
        git_command += ["--diff", base]
        untracked = set(_untracked_paths(repo_root, paths))
        git_paths = [path for path in paths if path not in untracked]
        binary = formatter_binary()
        if binary is not None:
            whole_file_diffs = [_whole_file_diff(repo_root, binary, path) for path in sorted(untracked)]
    diffs = list(whole_file_diffs)
    if git_paths:
        # Bytes, not text mode, so CRLF line endings reach the parser as they are.
        process = subprocess.run(
            [*git_command, "--", *git_paths], cwd=repo_root, env=formatter_environment(), check=False, capture_output=True
        )
        diff_text = process.stdout.decode("utf-8", errors="replace")
        # git clang-format exits 1 when it has a diff to show, so only an exit without one is a failure.
        if process.returncode != 0 and "diff --git " not in diff_text:
            raise RuntimeError(
                f"`{' '.join(git_command)}` failed in {repo_root} with exit code {process.returncode}: "
                f"{process.stderr.decode('utf-8', errors='replace').strip()}"
            )
        diffs.append(diff_text)
    return "\n".join(diffs)


def format_findings(repo_root: Path, base: Optional[str], staged: bool, changed: ChangedLines) -> List[Finding]:
    """One blocking `format` finding per clang-format rewrite that starts on a changed line.

    With staged, the index is formatted (`git clang-format --staged --diff`); otherwise the
    working tree against base, which must then be set. Only the files in changed are formatted.
    A missing formatter gives one advisory finding on the first changed line. Raises RuntimeError
    if a formatter fails.
    """
    if not changed:
        return []
    command = formatter_command()
    if command is None:
        first_path = min(changed)
        return [
            Finding(
                path=first_path,
                line=min(changed[first_path]),
                rule="clang-format-missing",
                message=FORMATTER_MISSING_MESSAGE,
                guide_section=guide_section(FORMATTING_SECTION),
                severity=Severity.ADVISORY,
            )
        ]
    diff_text = _formatter_diff(repo_root, command, base, staged, sorted(changed))
    return [
        Finding(
            path=hunk.path,
            line=hunk.line,
            rule=FORMAT_RULE,
            message=_hunk_message(hunk),
            guide_section=guide_section(FORMATTING_SECTION),
            severity=Severity.BLOCKING,
        )
        for hunk in parse_format_diff(diff_text)
        if hunk.line in changed.get(hunk.path, set())
    ]
