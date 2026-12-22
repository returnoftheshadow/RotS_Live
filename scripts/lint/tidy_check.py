"""The deep tier: clang-tidy's diagnostics on changed lines, each one an advisory finding.

clang-tidy runs once per changed .cpp file against the CMake compile database, with a line
filter naming every changed file and its changed lines, so it reports only on those lines. A
header it includes is reported only when the header is changed too. The checks and their
options live in the repository's .clang-tidy.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

from scripts.lint.changed_lines import ChangedLines
from scripts.lint.findings import Finding, Severity, guide_section
from scripts.lint.lexical_checks import is_posix_exempt

# The compile database CMake writes into its build tree.
COMPILE_DATABASE = "compile_commands.json"

# Where Homebrew's LLVM keeps clang-tidy on a Mac, used when PATH has none.
HOMEBREW_CLANG_TIDY = Path("/opt/homebrew/opt/llvm/bin/clang-tidy")

# The suffix of the source files clang-tidy runs on; headers are checked through them.
SOURCE_SUFFIX = ".cpp"

# The prefix of every deep-tier rule, before the clang-tidy check name.
RULE_PREFIX = "tidy:"

# The style-reference section each check cites; a check not listed cites REVIEWING_SECTION.
SECTION_BY_CHECK: Dict[str, int] = {
    "readability-braces-around-statements": 1,
    "readability-identifier-length": 2,
    "readability-identifier-naming": 2,
    "modernize-use-nullptr": 3,
    "google-readability-casting": 3,
    "portability-restrict-system-includes": 3,
    "cppcoreguidelines-macro-usage": 3,
    "cppcoreguidelines-no-malloc": 4,
    "modernize-avoid-c-arrays": 5,
    "bugprone-use-after-move": 5,
    "performance-unnecessary-copy-initialization": 5,
    "bugprone-unsafe-functions": 7,
    "cert-err34-c": 7,
    "readability-function-size": 8,
    "misc-use-anonymous-namespace": 8,
}

# The section cited by unlisted checks and by the tool-missing advisories.
REVIEWING_SECTION = 14

# The one check whose findings the POSIX-exempt files may ignore: they own platform code.
POSIX_HEADER_CHECK = "portability-restrict-system-includes"

# One diagnostic line: path, line, column, kind, message and the optional bracketed check names.
# The path is matched lazily, so a Windows drive letter's colon stays part of it.
DIAGNOSTIC_LINE = re.compile(
    r"^(?P<path>.+?):(?P<line>\d+):(?P<column>\d+): (?P<kind>warning|error|note): (?P<message>.*?)"
    r"(?: \[(?P<checks>[\w.,+-]+)\])?$"
)

# The kind of diagnostic that adds detail to the warning before it rather than standing alone.
NOTE_KIND = "note"

# The check name given to a diagnostic that names none.
UNNAMED_CHECK = "clang-diagnostic"

# What a missing clang-tidy reports, and how to install it.
CLANG_TIDY_MISSING_MESSAGE = (
    "clang-tidy is not installed, so the deep tier checked nothing; install it "
    "(macOS: brew install llvm; Ubuntu: apt install clang-tidy) or run make lint-deep in the container"
)


def tidy_binary() -> Optional[str]:
    """The clang-tidy to run: the one on PATH, else Homebrew LLVM's, which macOS keeps off PATH; None without either."""
    binary = shutil.which("clang-tidy")
    if binary is None and HOMEBREW_CLANG_TIDY.is_file():
        binary = str(HOMEBREW_CLANG_TIDY)
    return binary


def line_ranges(lines: Set[int]) -> List[List[int]]:
    """lines as sorted, inclusive [start, end] runs of consecutive numbers."""
    ranges: List[List[int]] = []
    for line in sorted(lines):
        if ranges and line == ranges[-1][1] + 1:
            ranges[-1][1] = line
        else:
            ranges.append([line, line])
    return ranges


def line_filter(repo_root: Path, changed: ChangedLines) -> str:
    """The --line-filter JSON naming each changed file by absolute path with its changed line runs."""
    entries = [
        {"name": str(repo_root / path), "lines": line_ranges(lines)} for path, lines in sorted(changed.items())
    ]
    return json.dumps(entries)


def _repository_path(raw_path: str, repo_root: Optional[Path]) -> Optional[str]:
    """raw_path relative to repo_root with forward slashes; None when it lies outside the repository.

    Without repo_root, raw_path is returned as it is. A relative raw_path is read from repo_root,
    where clang-tidy runs.
    """
    if repo_root is None:
        return raw_path
    root = os.path.realpath(repo_root)
    full_path = os.path.realpath(os.path.join(root, raw_path))
    relative = os.path.relpath(full_path, root)
    if relative == os.curdir or relative.startswith(os.pardir):
        return None
    return relative.replace(os.sep, "/")


def _check_name(checks: Optional[str]) -> str:
    """The first of a diagnostic's comma-separated check names; aliases follow it."""
    if not checks:
        return UNNAMED_CHECK
    return checks.split(",", 1)[0]


def _diagnostic_finding(path: str, line: int, check: str, message: str) -> Finding:
    """The advisory finding for one clang-tidy diagnostic."""
    return Finding(
        path=path,
        line=line,
        rule=RULE_PREFIX + check,
        message=message,
        guide_section=guide_section(SECTION_BY_CHECK.get(check, REVIEWING_SECTION)),
        severity=Severity.ADVISORY,
    )


def parse_tidy_output(text: str, repo_root: Optional[Path] = None) -> List[Finding]:
    """One advisory finding per clang-tidy warning or error in text, in order.

    Each note is appended, with its location, to the message of the diagnostic before it. With
    repo_root, paths become repository-relative and diagnostics outside the repository are
    dropped. A POSIX-header finding in a file that owns platform code is dropped. Source
    excerpts and other lines are ignored.
    """
    # Each kept diagnostic as its path, line, check and message parts, so notes can extend it.
    diagnostics: List[Tuple[str, int, str, List[str]]] = []
    # Whether the last warning or error was kept, so a dropped one's notes are dropped too.
    last_kept = False
    for text_line in text.splitlines():
        diagnostic_match = DIAGNOSTIC_LINE.match(text_line.rstrip("\r"))
        if diagnostic_match is None:
            continue
        path = _repository_path(diagnostic_match.group("path"), repo_root)
        line = int(diagnostic_match.group("line"))
        message = diagnostic_match.group("message")
        if diagnostic_match.group("kind") == NOTE_KIND:
            if last_kept:
                location = diagnostic_match.group("path") if path is None else path
                diagnostics[-1][3].append(f"note: {location}:{line}: {message}")
            continue
        check = _check_name(diagnostic_match.group("checks"))
        last_kept = path is not None and not (check == POSIX_HEADER_CHECK and is_posix_exempt(path))
        if last_kept:
            diagnostics.append((path, line, check, [message]))
    return [
        _diagnostic_finding(path, line, check, "; ".join(message_parts))
        for path, line, check, message_parts in diagnostics
    ]


def _advisory(path: str, line: int, rule: str, message: str) -> Finding:
    """An advisory about the deep tier itself, citing REVIEWING_SECTION."""
    return Finding(
        path=path,
        line=line,
        rule=rule,
        message=message,
        guide_section=guide_section(REVIEWING_SECTION),
        severity=Severity.ADVISORY,
    )


def _tool_missing(changed: ChangedLines, rule: str, message: str) -> List[Finding]:
    """One advisory on the first changed line of the first changed file."""
    first_path = min(changed)
    return [_advisory(first_path, min(changed[first_path]), rule, message)]


def _source_failed(source: str, lines: Set[int], process: subprocess.CompletedProcess) -> Finding:
    """The deep-tier-failed advisory on source's first changed line; the whole error goes to stderr."""
    error = process.stderr.strip()
    print(f"tidy_check: clang-tidy failed on {source} with exit code {process.returncode}: {error}", file=sys.stderr)
    first_error_line = error.splitlines()[0] if error else f"exit code {process.returncode}"
    return _advisory(
        source,
        min(lines),
        "deep-tier-failed",
        f"clang-tidy failed on {source}, so the deep tier checked nothing there: {first_error_line}",
    )


def tidy_findings(repo_root: Path, build_dir: Path, changed: ChangedLines) -> List[Finding]:
    """The clang-tidy findings on changed lines, from one clang-tidy run per changed .cpp file.

    A header finding reached through several sources is reported once. A missing clang-tidy or
    compile database gives one advisory on the first changed line instead. A source on which
    clang-tidy fails without printing a diagnostic, such as with a broken .clang-tidy, gives one
    deep-tier-failed advisory, and the other sources' findings are kept.
    """
    if not changed:
        return []
    binary = tidy_binary()
    if binary is None:
        return _tool_missing(changed, "clang-tidy-missing", CLANG_TIDY_MISSING_MESSAGE)
    if not (build_dir / COMPILE_DATABASE).is_file():
        return _tool_missing(
            changed,
            "compile-database-missing",
            f"{build_dir} has no {COMPILE_DATABASE}, so the deep tier checked nothing; configure that "
            "build tree with CMake first (make configure BUILD_DIR=...)",
        )
    filter_argument = "--line-filter=" + line_filter(repo_root, changed)
    findings: List[Finding] = []
    # The findings already reported, so a shared header's findings appear once.
    reported: Set[Finding] = set()
    sources = sorted(path for path in changed if path.endswith(SOURCE_SUFFIX) and (repo_root / path).is_file())
    for source in sources:
        process = subprocess.run(
            [binary, "-p", str(build_dir), "--quiet", filter_argument, str(repo_root / source)],
            cwd=repo_root,
            check=False,
            capture_output=True,
            text=True,
            errors="replace",
        )
        source_findings = parse_tidy_output(process.stdout, repo_root)
        # clang-tidy exits non-zero when a check reports an error, so only silence is a failure.
        printed_diagnostic = any(DIAGNOSTIC_LINE.match(text_line) for text_line in process.stdout.splitlines())
        if process.returncode != 0 and not printed_diagnostic:
            findings.append(_source_failed(source, changed[source], process))
            continue
        for finding in source_findings:
            if finding.line in changed.get(finding.path, set()) and finding not in reported:
                reported.add(finding)
                findings.append(finding)
    return findings
