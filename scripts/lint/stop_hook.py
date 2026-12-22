"""The Stop hook for Claude Code and Codex: keep an agent working until its changed C++ lines pass the blocking checks.

The agent's tool runs it when the agent tries to finish, with the hook payload on stdin. It runs
the linter's fast tier on the working tree's lines that are not pushed yet, and prints one line of
hook JSON, or nothing:

- blocking findings make the agent continue, with the findings as its next prompt;
- after MAX_STOPS_WITHOUT_PROGRESS blocked stops without fewer blocking findings, the agent may
  stop, and is told what remains; a new user message starts a new count only when it brings a
  finding the last count did not have;
- advisory findings alone are shown once;
- a base that does not resolve, or anything that breaks, never blocks; the missing base is
  reported once per session;
- with ROTS_LINT_SKIP set to 1 it checks nothing and prints nothing.

Its per-session state lives in <git-dir>/rots-lint/stop-<session_id>.json.
"""

from __future__ import annotations

import contextlib
import json
import os
import re
import subprocess
import sys
from collections import Counter
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import List, Optional, Tuple

from scripts.lint.changed_lines import BASE_ENVIRONMENT_VARIABLE, INTEGRATION_BRANCH, default_base, own_changes
from scripts.lint.findings import Finding, Severity, blocking, format_text
from scripts.lint.lint_changed import fast_tier_findings

# How many blocked stops in a row without fewer blocking findings before the agent may stop anyway.
MAX_STOPS_WITHOUT_PROGRESS = 3

# The most findings a block reason or message lists before summarizing the rest.
MAX_LISTED_FINDINGS = 30

# The first line of a block reason. The hook runs for every agent in the repository, and the
# working tree can hold another writer's edits, so the agent is kept to its own lines.
BLOCK_LEAD = (
    "Fix these style findings on your changed lines before finishing (docs/style-reference.md). "
    "Fix findings only on lines you wrote or changed in this session; leave lines another writer owns, "
    "and say which ones you left:"
)

# The line that introduces the advisory findings in a block reason.
ADVISORY_HEADING = "Advisory (no action required):"

# The first line of the message shown when only advisory findings remain.
ADVISORY_ONLY_LEAD = "Style advisories on your changed lines (no action required; docs/style-reference.md):"

# The message shown when there is no base to diff the working tree against.
UNRESOLVABLE_BASE_MESSAGE = (
    f"The style linter did not check this stop: {INTEGRATION_BRANCH} is missing here, so there is no base "
    f"to diff against. Set {BASE_ENVIRONMENT_VARIABLE} to a commit to check changed lines."
)

# The folder under the git directory that holds the hook's state files.
STATE_FOLDER = "rots-lint"

# Every character a session id may keep in a state file name; the rest are dropped.
UNSAFE_SESSION_CHARACTERS = re.compile(r"[^A-Za-z0-9_-]")

# The session id used when the payload's id has no safe character.
UNKNOWN_SESSION = "unknown"

# The prefix of every diagnostic the hook writes to stderr.
DIAGNOSTIC_PREFIX = "stop_hook:"

# The environment variable that turns the hook off when it is SKIP_VALUE.
SKIP_ENVIRONMENT_VARIABLE = "ROTS_LINT_SKIP"

# The value of SKIP_ENVIRONMENT_VARIABLE that turns the hook off.
SKIP_VALUE = "1"


@dataclass
class StopState:
    """What the hook remembers between one session's stops."""

    # How many stops in a row were blocked without fewer blocking findings.
    blocked_stops: int = 0
    # How many blocking findings the last blocked stop had.
    last_blocking_count: int = 0
    # Whether the advisory-only findings have been shown since the last clean stop.
    advisory_shown: bool = False
    # Whether this session has been told that the base does not resolve.
    base_message_shown: bool = False
    # What the last blocked stop found, as _finding_keys gives it.
    last_blocking_keys: List[str] = field(default_factory=list)


def _listed(findings: List[Finding], budget: int) -> Tuple[List[Finding], int]:
    """The first budget of findings by location; also how many were left out."""
    by_location = sorted(findings, key=lambda finding: (finding.path, finding.line))
    return by_location[:budget], max(0, len(by_location) - budget)


def _findings_text(blocking_findings: List[Finding], advisory_findings: List[Finding], advisory_heading: bool) -> str:
    """The blocking then advisory findings, MAX_LISTED_FINDINGS at most, with advisory_heading before the advisories.

    The cap counts findings, not lines: a format finding's suggested replacement spans several.
    """
    listed_blocking, blocking_left_out = _listed(blocking_findings, MAX_LISTED_FINDINGS)
    listed_advisory, advisory_left_out = _listed(advisory_findings, MAX_LISTED_FINDINGS - len(listed_blocking))
    lines = []
    if listed_blocking:
        lines.append(format_text(listed_blocking))
    if listed_advisory:
        if advisory_heading:
            lines.append(ADVISORY_HEADING)
        lines.append(format_text(listed_advisory))
    left_out = blocking_left_out + advisory_left_out
    if left_out:
        lines.append(f"... and {left_out} more (run make lint)")
    return "\n".join(lines)


def _finding_keys(findings: List[Finding]) -> List[str]:
    """One text per finding that stays the same when lines above it are added or removed."""
    return sorted(f"{finding.path}: {finding.rule}: {finding.message}" for finding in findings)


def _brings_new_findings(findings: List[Finding], known_keys: List[str]) -> bool:
    """Whether findings has a blocking finding, or one more of the same kind, that known_keys lacks."""
    return bool(Counter(_finding_keys(blocking(findings))) - Counter(known_keys))


def decide_stop(findings: List[Finding], state: StopState) -> Tuple[Optional[dict], StopState]:
    """The hook's JSON output for a stop with findings (None for silence) and the state to remember.

    No findings give None and a fresh state, which the caller deletes rather than saves unless
    it must remember base_message_shown.
    """
    blocking_findings = blocking(findings)
    advisory_findings = [finding for finding in findings if finding.severity is Severity.ADVISORY]
    if blocking_findings:
        blocking_count = len(blocking_findings)
        if blocking_count >= state.last_blocking_count:
            blocked_stops = state.blocked_stops + 1
        else:
            blocked_stops = 1
        new_state = StopState(
            blocked_stops,
            blocking_count,
            state.advisory_shown,
            last_blocking_keys=_finding_keys(blocking_findings),
        )
        if blocked_stops > MAX_STOPS_WITHOUT_PROGRESS:
            remaining = _findings_text(blocking_findings, [], advisory_heading=False)
            message = f"Style findings remain after {MAX_STOPS_WITHOUT_PROGRESS} attempts: {blocking_count} blocking.\n{remaining}"
            return {"systemMessage": message}, new_state
        reason = BLOCK_LEAD + "\n" + _findings_text(blocking_findings, advisory_findings, advisory_heading=True)
        return {"decision": "block", "reason": reason}, new_state
    if advisory_findings:
        new_state = StopState(0, 0, True)
        if state.advisory_shown:
            return None, new_state
        message = ADVISORY_ONLY_LEAD + "\n" + _findings_text([], advisory_findings, advisory_heading=False)
        return {"systemMessage": message}, new_state
    return None, StopState()


def state_file_name(session_id: str) -> str:
    """The state file's name for session_id, keeping only characters that are safe in a file name."""
    safe_id = UNSAFE_SESSION_CHARACTERS.sub("", session_id) or UNKNOWN_SESSION
    return f"stop-{safe_id}.json"


def _load_state(state_path: Path) -> StopState:
    """The state saved at state_path; a fresh state when there is none or it cannot be read."""
    try:
        saved = json.loads(state_path.read_text(encoding="utf-8"))
        return StopState(
            blocked_stops=int(saved["blocked_stops"]),
            last_blocking_count=int(saved["last_blocking_count"]),
            advisory_shown=bool(saved["advisory_shown"]),
            base_message_shown=bool(saved.get("base_message_shown", False)),
            last_blocking_keys=[str(key) for key in saved.get("last_blocking_keys", [])],
        )
    except (OSError, ValueError, TypeError, KeyError):
        return StopState()


def _save_state(state_path: Path, state: StopState) -> None:
    """Saves state at state_path, creating its folder; a write that fails only warns, so the stop goes on stateless."""
    try:
        state_path.parent.mkdir(parents=True, exist_ok=True)
        state_path.write_text(json.dumps(asdict(state)), encoding="utf-8")
    except OSError as error:
        print(f"{DIAGNOSTIC_PREFIX} could not save state to {state_path}: {error}", file=sys.stderr)


def _delete_state(state_path: Path) -> None:
    """Deletes the state at state_path if it is there; a delete that fails only warns."""
    try:
        state_path.unlink()
    except FileNotFoundError:
        pass
    except OSError as error:
        print(f"{DIAGNOSTIC_PREFIX} could not delete state at {state_path}: {error}", file=sys.stderr)


def _git_path(folder: str, option: str) -> Optional[Path]:
    """The path `git -C folder rev-parse option` prints, or None when folder is not in a repository."""
    process = subprocess.run(["git", "-C", folder, "rev-parse", option], check=False, capture_output=True, text=True)
    output = process.stdout.strip()
    if process.returncode != 0 or not output:
        return None
    return Path(output)


def _read_payload() -> Optional[dict]:
    """The hook payload on stdin, or None when it is empty or not a JSON object."""
    try:
        payload = json.loads(sys.stdin.read())
    except ValueError:
        return None
    return payload if isinstance(payload, dict) else None


def _hook_output(payload: dict) -> Optional[dict]:
    """The hook's output for payload, updating the session's state file; None for silence."""
    cwd = payload.get("cwd")
    if not isinstance(cwd, str) or not cwd:
        cwd = "."
    repo_root = _git_path(cwd, "--show-toplevel")
    git_dir = _git_path(cwd, "--absolute-git-dir")
    if repo_root is None or git_dir is None:
        return None
    state_path = git_dir / STATE_FOLDER / state_file_name(str(payload.get("session_id") or ""))
    state = _load_state(state_path)
    base = default_base(repo_root)
    if base is None:
        if state.base_message_shown:
            return None
        state.base_message_shown = True
        _save_state(state_path, state)
        return {"systemMessage": UNRESOLVABLE_BASE_MESSAGE}
    # Only the hook JSON may reach stdout; anything the linter prints goes to stderr.
    with contextlib.redirect_stdout(sys.stderr):
        findings = fast_tier_findings(repo_root, base, False, own_changes(repo_root, base))
    # A stop the hook did not cause follows a user message. Findings the agent already gave up on
    # keep their count, or every message would cost another MAX_STOPS_WITHOUT_PROGRESS turns.
    if payload.get("stop_hook_active") is not True and _brings_new_findings(findings, state.last_blocking_keys):
        state.blocked_stops = 0
    output, new_state = decide_stop(findings, state)
    new_state.base_message_shown = state.base_message_shown
    if findings or new_state.base_message_shown:
        _save_state(state_path, new_state)
    else:
        _delete_state(state_path)
    return output


def main() -> int:
    """Reads the Stop payload from stdin, prints the hook's one-line JSON output or nothing, and returns 0.

    Anything that goes wrong is written to stderr and lets the agent stop: a broken linter must
    never trap an agent. With SKIP_ENVIRONMENT_VARIABLE set to SKIP_VALUE it does nothing.
    """
    if os.environ.get(SKIP_ENVIRONMENT_VARIABLE) == SKIP_VALUE:
        return 0
    try:
        payload = _read_payload()
        if payload is None:
            return 0
        output = _hook_output(payload)
    # The hook's whole contract is to fail open, whatever breaks.
    except Exception as error:
        print(f"{DIAGNOSTIC_PREFIX} the style check failed, so this stop is allowed: {error!r}", file=sys.stderr)
        return 0
    if output is not None:
        print(json.dumps(output))
    return 0


if __name__ == "__main__":
    sys.exit(main())
