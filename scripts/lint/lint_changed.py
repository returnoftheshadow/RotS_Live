"""The linter's command line: check the C++ lines a change adds or edits and report what breaks the style.

The fast tier needs no build: the lexical, declaration and format checks. --deep adds the
clang-tidy tier, which reads the CMake compile database in --build-dir. Run it from anywhere
inside the repository:

    python -m scripts.lint.lint_changed [--base REF | --staged] [--deep] [--report markdown]

Exit codes: 1 when a finding blocks (unless --report-only), 2 when there is no base to diff
against, 3 when the linter itself crashes, otherwise 0. Only 1 means the change breaks the
style; a pre-commit hook lets any other failure through.
"""

from __future__ import annotations

import argparse
import importlib
import subprocess
import sys
import traceback
from pathlib import Path
from typing import List, Optional, Tuple

from scripts.lint.changed_lines import (
    BASE_ENVIRONMENT_VARIABLE,
    INTEGRATION_BRANCH,
    ChangedLines,
    default_base,
    staged_changes,
    working_tree_changes,
)
from scripts.lint.declaration_checks import declaration_findings
from scripts.lint.findings import Finding, Severity, blocking, format_markdown, format_text, guide_section
from scripts.lint.format_check import format_findings
from scripts.lint.lexical_checks import lexical_findings

# The module that supplies the deep tier's tidy_findings, imported only when --deep asks for it.
DEEP_TIER_MODULE = "scripts.lint.tidy_check"

# The style-reference section the deep tier's own advisories cite.
REVIEWING_SECTION = 14

# The style-reference section the formatter-failed advisory cites.
FORMATTING_SECTION = 1

# What clang-format's error says when .clang-format sets an option it does not know.
UNKNOWN_FORMATTER_KEY = "unknown key"

# What a formatter-failed advisory adds when the error is an unknown key: .clang-format uses
# options from clang-format 18.
FORMATTER_VERSION_HINT = "(needs clang-format 18 or later)"

# What --deep reports when the deep tier is not installed.
DEEP_TIER_MISSING_MESSAGE = "the clang-tidy deep tier is not installed in this checkout, so --deep checked nothing more"

# The exit code when a finding blocks.
EXIT_BLOCKING = 1

# The exit code when there is no base to diff against.
EXIT_NO_BASE = 2

# The exit code when the linter itself crashes, kept apart from EXIT_BLOCKING so a crash never
# reads as a finding that blocks.
EXIT_CRASHED = 3

# The exit codes, as the command line's help lists them.
EXIT_CODES_HELP = (
    "exit status: 0 when nothing blocks, 1 when a finding blocks (unless --report-only), "
    "2 when there is no base to diff against, 3 when the linter crashes"
)

# The suffix of a source file whose paired header sits beside it.
SOURCE_SUFFIX = ".cpp"

# The suffix of that paired header.
HEADER_SUFFIX = ".h"


def _first_changed_line(changed: ChangedLines) -> Tuple[str, int]:
    """The first changed file, by path, and its first changed line; changed must not be empty."""
    first_path = min(changed)
    return first_path, min(changed[first_path])


def _tool_failure(
    changed: ChangedLines, rule: str, section: int, tool: str, error: Exception, hint: str = ""
) -> List[Finding]:
    """One advisory on the first changed line saying tool failed, with the error's first line and any hint.

    The whole error goes to stderr. A tool that breaks, such as clang-format rejecting
    .clang-format, must never block a commit or an agent's stop, so its failure is reported
    rather than raised. No changes give no finding.
    """
    print(f"lint_changed: {tool} failed: {error}", file=sys.stderr)
    if not changed:
        return []
    path, line = _first_changed_line(changed)
    first_error_line = str(error).splitlines()[0] if str(error) else type(error).__name__
    message = f"{tool} failed, so it checked nothing: {first_error_line}"
    if hint:
        message += f" {hint}"
    return [
        Finding(
            path=path,
            line=line,
            rule=rule,
            message=message,
            guide_section=guide_section(section),
            severity=Severity.ADVISORY,
        )
    ]


def changed_lines(repo_root: Path, base: Optional[str], staged: bool) -> ChangedLines:
    """The lines to check: the index against HEAD with staged, else the working tree against base.

    Raises ValueError when base is None and staged is not set, and RuntimeError if git fails.
    """
    if staged:
        return staged_changes(repo_root)
    if base is None:
        raise ValueError("a working-tree check needs a base")
    return working_tree_changes(repo_root, base)


def _file_content(repo_root: Path, path: str, staged: bool) -> Optional[bytes]:
    """path's content in the index with staged, else in the working tree; None when it is not there."""
    if staged:
        process = subprocess.run(["git", "show", f":{path}"], cwd=repo_root, check=False, capture_output=True)
        return process.stdout if process.returncode == 0 else None
    file_path = repo_root / path
    return file_path.read_bytes() if file_path.is_file() else None


def _source_lines(content: bytes) -> List[str]:
    """content's lines without their LF or CRLF endings; only LF splits a line."""
    lines = content.decode("utf-8", errors="replace").split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    return [line[:-1] if line.endswith("\r") else line for line in lines]


def fast_tier_findings(repo_root: Path, base: Optional[str], staged: bool, changed: ChangedLines) -> List[Finding]:
    """The lexical, declaration and format findings on changed, read from the index with staged.

    A .cpp file's paired header is the .h beside it, read from the same place. A file that is no
    longer there is skipped. A formatter that fails gives one formatter-failed advisory instead
    of format findings.
    """
    findings: List[Finding] = []
    for path in sorted(changed):
        content = _file_content(repo_root, path, staged)
        if content is None:
            continue
        paired_header = None
        if path.endswith(SOURCE_SUFFIX):
            paired_header = _file_content(repo_root, path[: -len(SOURCE_SUFFIX)] + HEADER_SUFFIX, staged)
        findings.extend(lexical_findings(path, _source_lines(content), changed[path]))
        findings.extend(declaration_findings(path, content, changed[path], paired_header))
    try:
        findings.extend(format_findings(repo_root, base, staged, changed))
    except (RuntimeError, OSError) as error:
        hint = FORMATTER_VERSION_HINT if UNKNOWN_FORMATTER_KEY in str(error) else ""
        findings.extend(_tool_failure(changed, "formatter-failed", FORMATTING_SECTION, "clang-format", error, hint))
    return findings


def run_fast_tier(repo_root: Path, base: Optional[str], staged: bool) -> List[Finding]:
    """The fast tier's findings on the lines changed since base, or in the index with staged.

    base may be None only with staged. Raises ValueError otherwise, and RuntimeError if git fails.
    """
    return fast_tier_findings(repo_root, base, staged, changed_lines(repo_root, base, staged))


def deep_tier_findings(repo_root: Path, build_dir: Path, changed: ChangedLines) -> List[Finding]:
    """The deep tier's clang-tidy findings on changed.

    Without the deep tier, one deep-tier-missing advisory on the first changed line; when it
    raises, one deep-tier-failed advisory there instead.
    """
    try:
        tidy_check = importlib.import_module(DEEP_TIER_MODULE)
    except ImportError:
        if not changed:
            return []
        first_path, first_line = _first_changed_line(changed)
        return [
            Finding(
                path=first_path,
                line=first_line,
                rule="deep-tier-missing",
                message=DEEP_TIER_MISSING_MESSAGE,
                guide_section=guide_section(REVIEWING_SECTION),
                severity=Severity.ADVISORY,
            )
        ]
    try:
        return tidy_check.tidy_findings(repo_root, build_dir, changed)
    # The deep tier is a separate tool boundary; whatever it raises must not block.
    except Exception as error:
        return _tool_failure(changed, "deep-tier-failed", REVIEWING_SECTION, "the clang-tidy deep tier", error)


def _repository_root() -> Optional[Path]:
    """The top level of the repository holding the current folder, or None outside one."""
    process = subprocess.run(["git", "rev-parse", "--show-toplevel"], check=False, capture_output=True, text=True)
    if process.returncode != 0:
        return None
    return Path(process.stdout.strip())


def _argument_parser() -> argparse.ArgumentParser:
    """The command line's options."""
    parser = argparse.ArgumentParser(
        prog="python -m scripts.lint.lint_changed",
        description="Check the C++ lines a change adds or edits against docs/style-reference.md.",
        epilog=EXIT_CODES_HELP,
    )
    parser.add_argument(
        "--base",
        metavar="REF",
        help=f"diff the working tree against REF (default: ${BASE_ENVIRONMENT_VARIABLE}, else the merge-base "
        f"with {INTEGRATION_BRANCH})",
    )
    parser.add_argument("--staged", action="store_true", help="check the index against HEAD, as a pre-commit hook")
    parser.add_argument("--deep", action="store_true", help="also run clang-tidy against the compile database")
    parser.add_argument("--build-dir", default="build", metavar="DIR", help="the CMake build tree for --deep (default: build)")
    parser.add_argument("--report", choices=("text", "markdown"), default="text", help="the report format (default: text)")
    parser.add_argument("--report-only", action="store_true", help="exit 0 even when a finding blocks")
    return parser


def _run(arguments: argparse.Namespace) -> int:
    """Runs the linter with the parsed arguments, prints the report and returns the exit code."""
    repo_root = _repository_root()
    if repo_root is None:
        print("lint_changed: not inside a git repository", file=sys.stderr)
        return EXIT_NO_BASE
    base = arguments.base
    if not arguments.staged and base is None:
        base = default_base(repo_root)
        if base is None:
            print(
                f"lint_changed: no base to diff against: {INTEGRATION_BRANCH} is missing here. "
                f"Set {BASE_ENVIRONMENT_VARIABLE} to a commit, or pass --base REF.",
                file=sys.stderr,
            )
            return EXIT_NO_BASE
    try:
        changed = changed_lines(repo_root, base, arguments.staged)
    except RuntimeError as error:
        # An explicit --base that does not resolve lands here too.
        print(f"lint_changed: {error}", file=sys.stderr)
        return EXIT_NO_BASE
    findings = fast_tier_findings(repo_root, base, arguments.staged, changed)
    if arguments.deep:
        build_dir = Path(arguments.build_dir)
        if not build_dir.is_absolute():
            build_dir = repo_root / build_dir
        findings.extend(deep_tier_findings(repo_root, build_dir, changed))
    blocking_count = len(blocking(findings))
    if arguments.report == "markdown":
        print(format_markdown(findings))
    else:
        report = format_text(findings)
        if report:
            print(report)
        print(f"{blocking_count} blocking, {len(findings) - blocking_count} advisory")
    if blocking_count > 0 and not arguments.report_only:
        return EXIT_BLOCKING
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    """Runs the linter with argv (default: the process arguments), prints the report and returns the exit code.

    A crash prints its traceback to stderr and returns EXIT_CRASHED.
    """
    arguments = _argument_parser().parse_args(argv)
    try:
        return _run(arguments)
    # Python exits 1 on an uncaught exception, the blocking code, so a crash would stop a commit.
    except Exception:
        print("lint_changed: the linter crashed, so nothing was checked:", file=sys.stderr)
        traceback.print_exc(file=sys.stderr)
        return EXIT_CRASHED


if __name__ == "__main__":
    sys.exit(main())
