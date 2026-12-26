#!/usr/bin/env python3
"""Deploy RotS source and help files to one port on the game server.

    scripts/deploy.py deploy <env> <user>@<host> <ssh-port> [--ref <tag|sha>] [--dry-run] [--restart]
                             [--world-backup] [--password <password>]
    scripts/deploy.py revert <env> <user>@<host> <ssh-port> [--password <password>]

For now only live, test, zzz-forge-test and zzz-forge-test-4k can be deployed or reverted, and only
live and test can be restarted.
The login and ssh port are arguments with no defaults, so this file never records them.
--ref deploys a deploy tag (such as test-2026-10-21) or a full commit SHA instead of the checkout: from
a temporary worktree, with no pull and no branch check, so live can get what test already runs. A tag
must be one this script made, and for live the commit must be on the checkout's local release-frodo.
--world-backup (with --restart) replaces the restart with: stop the service, tar the game data into
<port>/backups/deploy/rots_world_YY_MM_DD[_N].tar.gz, start it again; then it removes that folder's
backups older than its 10 newest backup days.
Each deploy also uploads src/build_commit.h, which tells the game which commit it is built from (shown by
its perf command). Uploading source by hand leaves the old one there: see docs/Running the Game.md.
Design: docs/superpowers/specs/2026-09-13-deploy-script-design.md
"""

import argparse
import datetime
import os
import re
import shlex
import signal
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable, List, Optional, Sequence, Tuple


REPO_ROOT = Path(__file__).resolve().parent.parent
DEPLOY_BRANCH = "release-frodo"
# Deploy tags are shared through the main repo. A URL rather than a remote name, because remote
# names differ between checkouts.
TAG_REMOTE = "git@github.com:returnoftheshadow/RotS_Live.git"
HELP_DIR = "lib/text"
COMMIT_HEADER = "build_commit.h"  # in the port's src/; written for each deploy, never in the repo
DEPLOY_MARKER = "DEPLOY_IN_PROGRESS"  # relative to the port's src/; only used for envs with backup=True
PORT_DIR_PATTERN = re.compile(r"^/rots/[a-z0-9-]+$")
# --world-backup tars these lib/ folders while the game is stopped, into WORLD_BACKUP_DIR (relative to
# the port dir, so nothing outside the game dir is written). Only names matching WORLD_BACKUP_PATTERN
# are ever pruned, and every file of the WORLD_BACKUP_KEEP_DAYS newest dates is kept.
WORLD_DIRS = ("accounts", "players", "plrobjs", "exploits", "world")
WORLD_BACKUP_DIR = "backups/deploy"
WORLD_BACKUP_KEEP_DAYS = 10
WORLD_BACKUP_PATTERN = re.compile(r"rots_world_([0-9]{2})_([0-9]{2})_([0-9]{2})(?:_([2-9]|[1-9][0-9]+))?\.tar\.gz")
# How long the service must stay active after the start before the world backup step calls it started.
WORLD_START_SETTLE_SECONDS = 5
# Exit statuses of world_backup_command, so the report can say what state the game was left in.
WORLD_BACKUP_NOT_STOPPED = 20
WORLD_BACKUP_STOP_FAILED = 21
WORLD_BACKUP_FAILED = 22
WORLD_BACKUP_START_FAILED = 23
# ssh's own status when it fails or the connection drops; the remote script never exits with it.
SSH_CONNECTION_LOST = 255
# The ssh control socket has to fit in a Unix socket path (about 108 bytes), so it lives under
# /tmp rather than a possibly long $TMPDIR.
SOCKET_PARENT = "/tmp"
# --password reaches ssh through this environment variable and an SSH_ASKPASS helper, so it is never
# written to disk or put on another command line.
PASSWORD_ENV = "ROTS_DEPLOY_PASSWORD"

BOLD_RED = "1;31"
BOLD_MAGENTA = "1;35"
YELLOW = "33"
GREEN = "32"
CYAN = "36"


class DeployError(Exception):
    """A deploy step failed; the message says why."""


class CommandError(DeployError):
    """A command exited non-zero; status is its exit status."""

    def __init__(self, message: str, status: int):
        super().__init__(message)
        self.status = status


# ---------------------------------------------------------------------------------------------
# Environments and arguments
# ---------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class SourceEdit:
    path: str  # relative to src/
    old_line: str
    new_line: str


BIG_BROTHER_OFF = SourceEdit("big_brother.h", "#define USE_BIG_BROTHER 1", "#define USE_BIG_BROTHER 0")
# Lets level 93 immortals run "shutdown" (and so "shutdown reboot"); the repo default is level 96.
SHUTDOWN_AT_GOD = SourceEdit(
    "interpre.cpp",
    "    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GRGOD - 1, FALSE, SCMD_SHUTDOWN,",
    "    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GOD, FALSE, SCMD_SHUTDOWN,")


@dataclass(frozen=True)
class Env:
    name: str
    dir_name: str
    color: str
    backup: bool
    tag_prefix: Optional[str]
    source_edits: Tuple[SourceEdit, ...] = ()
    require_branch: bool = True
    # For now only envs marked deployable may be deployed or reverted.
    deployable: bool = False
    # The systemd service `deploy --restart` restarts; envs without one refuse --restart.
    restart_service: Optional[str] = None


ENVS = {
    env.name: env
    for env in (
        Env("live", "live-default3791", BOLD_RED, backup=True, tag_prefix="live-", deployable=True,
            restart_service="rotslive"),
        Env("4k", "live-pkarena4000", BOLD_MAGENTA, backup=True, tag_prefix="4k-",
            source_edits=(BIG_BROTHER_OFF,)),
        # The test port may be deployed from a feature branch, and is still tagged.
        Env("test", "dev-building4802", YELLOW, backup=True, tag_prefix="test-",
            source_edits=(SHUTDOWN_AT_GOD,), require_branch=False, deployable=True,
            restart_service="rotsbuilding"),
        # The coding port keeps no backups (docs/Running the Game.md).
        Env("coders", "dev-coding4810", GREEN, backup=False, tag_prefix="coders-"),
        # Test targets: never tagged, and deployable from a feature branch.
        Env("zzz-forge-test", "zzz-forge-test", CYAN, backup=True, tag_prefix=None,
            require_branch=False, deployable=True),
        Env("zzz-forge-test-4k", "zzz-forge-test", CYAN, backup=True, tag_prefix=None,
            source_edits=(BIG_BROTHER_OFF,), require_branch=False, deployable=True),
    )
}


def port_dir(env: Env) -> str:
    """The env's directory on the server, refusing anything that is not a plain /rots/<name>."""
    path = f"/rots/{env.dir_name}"
    if not PORT_DIR_PATTERN.match(path):
        raise DeployError(f"refusing to run remote commands against {path!r}")
    return path


@dataclass(frozen=True)
class Server:
    user: str
    host: str
    port: int

    @property
    def login(self) -> str:
        return f"{self.user}@{self.host}"


LOGIN_PART_PATTERN = re.compile(r"^[A-Za-z0-9._][A-Za-z0-9._-]*$")


def parse_login(value: str) -> Tuple[str, str]:
    user, _, host = value.partition("@")
    if (value.count("@") != 1 or not LOGIN_PART_PATTERN.match(user) or not LOGIN_PART_PATTERN.match(host)):
        raise argparse.ArgumentTypeError(f"expected <user>@<host>, got {value!r}")
    return user, host


def parse_port(value: str) -> int:
    if not value.isdigit() or not 1 <= int(value) <= 65535:
        raise argparse.ArgumentTypeError(f"expected an ssh port number, got {value!r}")
    return int(value)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="deploy.py", description="Deploy RotS to a port on the game server.")
    commands = parser.add_subparsers(dest="command", required=True)
    deploy_parser = commands.add_parser("deploy", help="upload, build, and tag one env")
    revert_parser = commands.add_parser("revert", help="restore one env from its src/backup and relink")
    for command_parser in (deploy_parser, revert_parser):
        command_parser.add_argument("env", choices=list(ENVS))
        command_parser.add_argument("login", type=parse_login, metavar="user@host")
        command_parser.add_argument("port", type=parse_port, metavar="ssh-port")
        command_parser.add_argument("--password",
            help="answer the ssh login password prompt with this; sudo still asks for its own")
    deploy_parser.add_argument("--ref", metavar="tag|sha",
        help="deploy this deploy tag (e.g. test-2026-10-21, as made by this script) or full commit SHA "
             "from a temporary worktree, instead of the checkout; nothing is pulled")
    deploy_parser.add_argument("--dry-run", action="store_true",
        help="run the local checks and print every step; change nothing "
             "(with --ref, a temporary worktree is still added and removed)")
    deploy_parser.add_argument("--restart", action="store_true",
        help="after a successful deploy, restart the port's service with sudo ("
             + ", ".join(name for name, env in ENVS.items() if env.restart_service) + " only)")
    deploy_parser.add_argument("--world-backup", action="store_true",
        help=f"with --restart: stop the service, back up lib/{{{','.join(WORLD_DIRS)}}} to "
             f"<port>/{WORLD_BACKUP_DIR}, then start it; keeps the {WORLD_BACKUP_KEEP_DAYS} newest backup days")
    return parser


# ---------------------------------------------------------------------------------------------
# Help files
# ---------------------------------------------------------------------------------------------

HELP_CHAPTER_PATTERN = re.compile(r'"text/([^"/]+)"')


def help_files(tracked: Iterable[str]) -> List[str]:
    """The lib/text files every deploy uploads: the help tables (*_tbl) and the plain HELP page."""
    names = []
    for path in tracked:
        directory, _, name = path.rpartition("/")
        if directory == HELP_DIR and (name == "help" or name.endswith("_tbl")):
            names.append(name)
    return sorted(names)


def help_chapters(consts_text: str) -> List[str]:
    """The help files the game indexes: the "text/<name>" entries of help_content[] in consts.cpp."""
    start = consts_text.find("help_content[]")
    if start < 0:
        raise DeployError("could not find help_content[] in src/consts.cpp")
    end = consts_text.find("};", start)
    return HELP_CHAPTER_PATTERN.findall(consts_text[start:end])


def check_help_format(name: str, text: str) -> List[str]:
    """Problems that would break build_help_index (modify.cpp) or do_help (act_info.cpp).

    Both treat any line starting with '#' as the end of an entry, and '#~' as the end of the file.
    """
    lines = text.split("\n")
    while lines and not lines[-1].strip():
        lines.pop()
    problems = []
    for number, line in enumerate(lines, start=1):
        marker = line.rstrip()
        if not line.startswith("#") or marker == "#" or (marker == "#~" and number == len(lines)):
            continue
        if marker == "#~":
            problems.append(f"{HELP_DIR}/{name}:{number}: '#~' before the end of the file hides every entry after it")
        else:
            problems.append(f"{HELP_DIR}/{name}:{number}: starts with '#', which ends the entry here: {line!r}")
    if not lines or lines[-1].rstrip() != "#~":
        problems.append(f"{HELP_DIR}/{name}: does not end with a '#~' line")
    return problems


def check_help_tables(repo: Path, tracked: Iterable[str]) -> List[str]:
    tracked = set(tracked)
    problems = []
    for chapter in help_chapters((repo / "src" / "consts.cpp").read_text(errors="replace")):
        path = f"{HELP_DIR}/{chapter}"
        if path not in tracked:
            problems.append(f"{path}: listed in src/consts.cpp help_content[] but not tracked in git")
            continue
        problems.extend(check_help_format(chapter, (repo / path).read_text(errors="replace")))
    return problems


# ---------------------------------------------------------------------------------------------
# The local checkout
# ---------------------------------------------------------------------------------------------

TAG_DATE_PATTERN = re.compile(r"^(\d{4}-\d{2}-\d{2})(?:-(\d+))?$")


def git(repo: Path, *args: str) -> str:
    result = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True)
    if result.returncode != 0:
        raise DeployError(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result.stdout


def current_branch(repo: Path) -> str:
    return git(repo, "rev-parse", "--abbrev-ref", "HEAD").strip()


FULL_SHA_PATTERN = re.compile(r"^[0-9a-f]{40}$")
DATE_SUFFIX = r"[0-9]{4}-[0-9]{2}-[0-9]{2}(?:-[0-9]+)?"
# A --ref worktree this script made: <SOCKET_PARENT>/rots-deploy-XXXXXXXX/ref-worktree.
OWN_WORKTREE_PATTERN = re.compile(
    rf"^{re.escape(os.path.realpath(SOCKET_PARENT))}/rots-deploy-[A-Za-z0-9_]+/ref-worktree$"
)
# The first line of every tag create_tag() writes.
DEPLOYED_LINE_PATTERN = re.compile(r"^Deployed ([0-9a-f]{40}) to [a-z0-9-]+ \(")


def deploy_tag_pattern() -> "re.Pattern[str]":
    """<prefix>YYYY-MM-DD[-N] for every env that is tagged."""
    prefixes = sorted({re.escape(env.tag_prefix) for env in ENVS.values() if env.tag_prefix})
    return re.compile(rf"^(?:{'|'.join(prefixes)}){DATE_SUFFIX}$")


def check_ref_name(ref: str) -> str:
    """'tag' for a deploy tag name, 'commit' for a full lowercase SHA; anything else stops the deploy.

    Only these two shapes are allowed, so --ref can never name a branch, a revision expression, or
    something git would read as an option.
    """
    if FULL_SHA_PATTERN.fullmatch(ref):
        return "commit"
    if deploy_tag_pattern().fullmatch(ref):
        return "tag"
    raise DeployError(f"--ref must be a deploy tag such as test-2026-10-21 or a full 40-character lowercase "
                      f"commit SHA, not {ref!r}")


def check_src_extras(repo: Path) -> None:
    """Stop when src/ holds files that are not committed, which `put -r *` would upload."""
    extras = []
    status = git(repo, "status", "--porcelain", "--ignored", "--untracked-files=all", "--", "src")
    for line in status.splitlines():
        path = line[3:].strip('"')
        # `put -r *` skips names starting with '.', such as src/.remember/.
        if not path.split("/")[1].startswith("."):
            extras.append(path)
    if extras:
        raise DeployError("src/ has untracked or ignored files that `put -r *` would upload: " + ", ".join(extras))


def check_checkout(repo: Path, env: Env) -> List[str]:
    """Stop on anything that would deploy the wrong files; return warnings worth showing."""
    if git(repo, "status", "--porcelain", "--untracked-files=no").strip():
        raise DeployError("the checkout has uncommitted changes; commit or stash them first")
    check_src_extras(repo)
    branch = current_branch(repo)
    if branch == DEPLOY_BRANCH:
        return []
    message = f"the checkout is on {branch!r}, not {DEPLOY_BRANCH!r}"
    if env.require_branch:
        raise DeployError(message)
    return [message + f"; deploying it without pulling because {env.name} allows any branch"]


def next_tag_name(prefix: str, day: datetime.date, existing: Iterable[str]) -> str:
    existing = set(existing)
    base = f"{prefix}{day.isoformat()}"
    name, count = base, 1
    while name in existing:
        count += 1
        name = f"{base}-{count}"
    return name


def previous_tag(prefix: str, existing: Iterable[str]) -> Optional[str]:
    """The latest <prefix>YYYY-MM-DD[-N] tag, or None."""
    dated = []
    for tag in existing:
        match = TAG_DATE_PATTERN.match(tag[len(prefix):]) if tag.startswith(prefix) else None
        if match:
            dated.append((match.group(1), int(match.group(2) or 1), tag))
    return max(dated)[2] if dated else None


def help_changes_line(previous: Optional[str], changed: Sequence[str]) -> str:
    if previous is None:
        return "Help changes: first tagged deploy"
    return f"Help changes since {previous}: {', '.join(changed) if changed else 'none'}"


def check_deploy_tag(name: str, kind: str, message: str, sha: str) -> None:
    """Stop unless refs/tags/<name> is an annotated tag this script wrote for the commit it points to.

    A tag pushed by hand with a deploy tag's name proves nothing about what it points at.
    """
    match = DEPLOYED_LINE_PATTERN.match(message) if kind == "tag" else None
    if match is None:
        raise DeployError(f"--ref {name} is not a tag deploy.py made (an annotated tag starting "
                          f"'Deployed <sha> to <env> ('); refusing to deploy it")
    if match.group(1) != sha:
        raise DeployError(f"--ref {name} says it deployed {match.group(1)[:7]} but points at {sha[:7]}; "
                          f"refusing to deploy it")


def tag_message(env: Env, sha: str, help_line: str, ref: Optional[str] = None) -> str:
    source = f" from {ref}" if ref else ""
    return f"Deployed {sha} to {env.name} ({port_dir(env)}){source}.\n\n{help_line}\n"


def fetch_tags_args(remote: str, prefix: str) -> List[str]:
    """git arguments that copy the remote's <prefix>* tags, and no others, into the checkout."""
    return ["fetch", "--no-tags", remote, f"refs/tags/{prefix}*:refs/tags/{prefix}*"]


def push_tag_args(remote: str, name: str) -> List[str]:
    return ["push", remote, f"refs/tags/{name}"]


class Checkout:
    """The local git checkout being deployed.

    With a ref, the files come from a detached worktree of that commit under work_dir instead, and
    `repo` points at it from prepare() until close(). The checkout itself is never pulled or changed;
    tags are shared between worktrees, so tagging works the same either way.
    """

    def __init__(self, repo: Path, tag_remote: str = TAG_REMOTE, ref: Optional[str] = None,
                 work_dir: Optional[Path] = None):
        if ref is not None and work_dir is None:
            raise ValueError("a ref needs a work_dir to hold its worktree")
        self.main_repo = repo
        self.repo = repo
        self.tag_remote = tag_remote
        self.ref = ref
        self.work_dir = work_dir
        self.worktree: Optional[Path] = None

    def fetch_tags(self, prefix: str) -> None:
        """Bring in tags other deployers pushed, so the next tag name is not already taken."""
        git(self.repo, *fetch_tags_args(self.tag_remote, prefix))

    def push_tag(self, name: str) -> None:
        git(self.repo, *push_tag_args(self.tag_remote, name))

    def prepare(self, env: Env, dry_run: bool) -> List[str]:
        if self.ref is not None:
            return self._prepare_ref(env)
        warnings = check_checkout(self.repo, env)
        if not dry_run and current_branch(self.repo) == DEPLOY_BRANCH:
            git(self.repo, "pull", "--ff-only")
        return warnings

    def _resolve_ref(self, env: Env) -> str:
        kind = check_ref_name(self.ref)
        # refs/tags/ so a branch with a tag's name is never taken for it.
        name = f"refs/tags/{self.ref}" if kind == "tag" else self.ref
        try:
            sha = git(self.main_repo, "rev-parse", "--verify", "--end-of-options", f"{name}^{{commit}}").strip()
        except DeployError:
            how = (shlex.join(["git", "fetch", self.tag_remote, "tag", self.ref]) if kind == "tag"
                   else f"pull {DEPLOY_BRANCH}")
            raise DeployError(f"--ref {self.ref} not found in this checkout; fetch it first ({how})") from None
        if kind == "tag":
            tag_kind = git(self.main_repo, "cat-file", "-t", name).strip()
            message = git(self.main_repo, "for-each-ref", "--format=%(contents)", name) if tag_kind == "tag" else ""
            check_deploy_tag(self.ref, tag_kind, message, sha)
        # Tags too: test may be deployed, and tagged, from a feature branch.
        if env.require_branch and not self._on_deploy_branch(sha):
            raise DeployError(f"--ref {self.ref} ({sha[:7]}) is not on this checkout's local {DEPLOY_BRANCH}, "
                              f"which {env.name} requires; pull {DEPLOY_BRANCH} if it was merged since")
        return sha

    def _on_deploy_branch(self, sha: str) -> bool:
        result = subprocess.run(["git", "-C", str(self.main_repo), "merge-base", "--is-ancestor", sha,
                                 f"refs/heads/{DEPLOY_BRANCH}"], capture_output=True, text=True)
        return result.returncode == 0

    def _prepare_ref(self, env: Env) -> List[str]:
        sha = self._resolve_ref(env)
        self._forget_stale_worktrees()
        # Recorded before the add, so close() cleans up even when the add is interrupted.
        self.worktree = self.work_dir / "ref-worktree"
        self.repo = self.worktree
        # No hooks: nothing may change the files between the commit and the upload.
        git(self.main_repo, "-c", "core.hooksPath=/dev/null", "worktree", "add", "--quiet", "--detach",
            str(self.worktree), sha)
        changed = git(self.worktree, "status", "--porcelain", "--ignored", "--untracked-files=all", "--",
                      "src", HELP_DIR).splitlines()
        if changed:
            raise DeployError("the --ref worktree does not match its commit: " + ", ".join(changed))
        return [f"deploying --ref {self.ref} ({sha[:7]}) from a temporary worktree; "
                f"the checkout is not pulled and its branch is not checked"]

    def _worktrees(self) -> List[Tuple[str, bool]]:
        """(path, prunable) for every worktree of the checkout."""
        entries: List[Tuple[str, bool]] = []
        for line in git(self.main_repo, "worktree", "list", "--porcelain").splitlines():
            if line.startswith("worktree "):
                entries.append((os.path.realpath(line[len("worktree "):]), False))
            elif line.startswith("prunable") and entries:
                entries[-1] = (entries[-1][0], True)
        return entries

    def _forget_stale_worktrees(self) -> None:
        """Forget --ref worktrees a killed run left behind. Never touches any other worktree. Best effort."""
        try:
            for path, prunable in self._worktrees():
                if prunable and OWN_WORKTREE_PATTERN.match(path):
                    git(self.main_repo, "worktree", "remove", "--force", path)
        except DeployError:
            pass

    def close(self) -> Optional[str]:
        """Remove this run's --ref worktree, if it was added; a warning when that fails. Safe to call twice.

        Never raises: by now the deploy has finished or failed, and a cleanup error must not hide that.
        """
        if self.worktree is None:
            return None
        worktree, self.worktree, self.repo = self.worktree, None, self.main_repo
        path = os.path.realpath(worktree)
        try:
            if any(entry == path for entry, _ in self._worktrees()):
                git(self.main_repo, "worktree", "remove", "--force", path)
        except DeployError as error:
            return (f"could not remove the temporary worktree {path}: {error}\n"
                    f"  To clean up: git -C {shlex.quote(str(self.main_repo))} worktree remove --force "
                    f"{shlex.quote(path)}")
        return None

    def head(self) -> Tuple[str, str]:
        sha, _, subject = git(self.repo, "log", "-1", "--format=%H%x00%s").strip().partition("\0")
        return sha, subject

    def _tracked_help_dir(self) -> List[str]:
        return git(self.repo, "ls-files", "--", HELP_DIR).splitlines()

    def help_files(self) -> List[str]:
        return help_files(self._tracked_help_dir())

    def help_problems(self) -> List[str]:
        return check_help_tables(self.repo, self._tracked_help_dir())

    def create_tag(self, env: Env, sha: str, help_names: Sequence[str], day: datetime.date) -> str:
        existing = git(self.repo, "tag", "--list").split()
        previous = previous_tag(env.tag_prefix, existing)
        changed: List[str] = []
        if previous is not None:
            paths = [f"{HELP_DIR}/{name}" for name in help_names]
            diff = git(self.repo, "diff", "--name-only", previous, sha, "--", *paths)
            changed = [path.rpartition("/")[2] for path in diff.split()]
        name = next_tag_name(env.tag_prefix, day, existing)
        message = tag_message(env, sha, help_changes_line(previous, changed), self.ref)
        git(self.repo, "tag", "-a", name, sha, "-m", message)
        return name


# ---------------------------------------------------------------------------------------------
# Remote commands (POSIX sh, run through ssh)
# ---------------------------------------------------------------------------------------------


def q(text: str) -> str:
    return shlex.quote(text)


def _help_paths(env: Env, help_names: Sequence[str]) -> str:
    return " ".join(q(f"{port_dir(env)}/{HELP_DIR}/{name}") for name in help_names)


def missing_dirs_command(env: Env) -> str:
    base = port_dir(env)
    dirs = " ".join(q(f"{base}/{sub}") for sub in ("src", "bin", HELP_DIR))
    return f'for d in {dirs}; do [ -d "$d" ] || {{ echo "missing directory: $d"; exit 1; }}; done'


def outside_links_command(env: Env) -> str:
    """Exits 1, listing them, when src, bin, lib/text, or a symlink under them resolves outside the port dir.

    Nothing outside the port's game dir may ever be modified, and chmod, chown, sftp and cp would all act
    through such a link.
    """
    base = port_dir(env)
    paths = " ".join(q(f"{base}/{sub}") for sub in ("src", "bin", HELP_DIR))
    message = q(f"refusing to continue: these symlinks point outside {base}, "
                "and nothing outside the game dir may be touched:")
    return (
        f"base=$(readlink -m {q(base)}); "
        "links=$( { "
        f'for p in {paths}; do [ ! -L "$p" ] || printf \'%s\\n\' "$p"; done; '
        f"find -H {paths} -mindepth 1 -type l 2>/dev/null; "
        "} | while IFS= read -r l; do "
        't=$(readlink -m "$l"); '
        'case "$t" in "$base"|"$base"/*) ;; *) printf \'%s -> %s\\n\' "$l" "$t" ;; esac; '
        "done ); "
        f'[ -z "$links" ] || {{ echo {message}; printf \'%s\\n\' "$links"; exit 1; }}'
    )


def unfinished_deploy_command(env: Env, server: Server) -> str:
    """Refuses to continue when the previous deploy to this env did not finish."""
    base = port_dir(env)
    marker = q(f"{base}/src/{DEPLOY_MARKER}")
    message = q(f"{DEPLOY_MARKER} is present in {base}/src; the previous deploy did not finish. "
                f"Run scripts/deploy.py revert {env.name} {server.login} {server.port} before deploying again.")
    return f'[ ! -e {marker} ] || {{ echo {message}; exit 1; }}'


def mark_deploy_started_command(env: Env) -> str:
    base = port_dir(env)
    return f"touch {q(f'{base}/src/{DEPLOY_MARKER}')}"


def mark_deploy_finished_command(env: Env) -> str:
    base = port_dir(env)
    return f"rm -f {q(f'{base}/src/{DEPLOY_MARKER}')}"


def unwritable_command(env: Env, help_names: Sequence[str]) -> str:
    """Prints one line per path the ssh user cannot write, and nothing when everything is writable."""
    base = port_dir(env)
    text_dir = f"{base}/{HELP_DIR}"
    return (
        f"find {q(base + '/src')} {q(base + '/bin')} ! -writable -print 2>&1; "
        f"[ -w {q(text_dir)} ] || echo {q(text_dir)}; "
        f'for f in {_help_paths(env, help_names)}; do [ ! -e "$f" ] || [ -w "$f" ] || echo "$f"; done; true'
    )


def chown_command(env: Env, user: str, help_names: Sequence[str]) -> str:
    """Gives the ssh user src, bin and lib/text, everything inside src and bin, and the help files."""
    base = port_dir(env)
    return (
        # -H follows src and bin only if they are themselves symlinks, which the outside-links check keeps
        # inside the port. -h changes a symlink, never what it points to.
        f"sudo find -H {q(base + '/src')} {q(base + '/bin')} -exec chown -h {q(user)} {{}} + && "
        f"sudo chown -h {q(user)} {q(base + '/' + HELP_DIR)} && "
        f'for f in {_help_paths(env, help_names)}; do [ ! -e "$f" ] || sudo chown -h {q(user)} "$f" || exit 1; done'
    )


def backup_command(env: Env, help_names: Sequence[str]) -> str:
    """Refresh src/backup with everything in src plus the server's current help files.

    Runs before make clean so the .o files come along and a revert only relinks. The old backup is
    replaced only once the new copy is complete.
    """
    base = port_dir(env)
    text_dir = q(f"{base}/{HELP_DIR}")
    names = " ".join(q(name) for name in help_names)
    return (
        f"cd {q(base + '/src')} && rm -rf backup.new && mkdir backup.new && "
        "find . -mindepth 1 -maxdepth 1 ! -name backup ! -name backup.new -exec cp -rp -t backup.new {} + && "
        "mkdir backup.new/lib-text && "
        f'for f in {names}; do [ ! -e {text_dir}/"$f" ] || cp -p {text_dir}/"$f" backup.new/lib-text/ || exit 1; done && '
        "rm -rf backup && mv backup.new backup"
    )


def sftp_quote(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_commit_header(folder: Path, sha: str) -> Path:
    """Write the header that tells the game which commit it is built from.

    It goes in the run's own temporary folder: in the checkout's src/ a leftover would stop the next deploy
    and name the wrong commit in local builds.
    """
    path = folder / COMMIT_HEADER
    path.write_text("// Written by scripts/deploy.py for each deploy. Do not edit or commit.\n"
                    f'#define ROTS_BUILD_COMMIT "{sha[:8]}"\n')
    return path


def sftp_batch(env: Env, repo: Path, help_names: Sequence[str], commit_header: Path) -> str:
    base = port_dir(env)
    lines = [
        f"lcd {sftp_quote(str(repo / 'src'))}",
        f"cd {sftp_quote(base + '/src')}",
        "put -r *",
        f"lcd {sftp_quote(str(commit_header.parent))}",
        f"put {sftp_quote(commit_header.name)}",
        f"lcd {sftp_quote(str(repo / HELP_DIR))}",
        f"cd {sftp_quote(base + '/' + HELP_DIR)}",
    ]
    lines += [f"put {sftp_quote(name)}" for name in help_names]
    return "\n".join(lines) + "\n"


def _sed_pattern(text: str) -> str:
    return re.sub(r"([\\/.*\[\]^$])", r"\\\1", text)


def _sed_replacement(text: str) -> str:
    return re.sub(r"([\\/&])", r"\\\1", text)


def source_edit_command(env: Env, edit: SourceEdit) -> str:
    """Swap one exact line, counting a line with or without a trailing CR as a match.

    Many files in src/ are stored with CRLF line endings, so the uploaded copy's lines end in "\\r";
    the edit keeps whichever ending the line had.
    """
    path = q(f"{port_dir(env)}/src/{edit.path}")
    old, new = q(edit.old_line), q(edit.new_line)
    script = q(f"s/^{_sed_pattern(edit.old_line)}\\(\\r\\{{0,1\\}}\\)$/{_sed_replacement(edit.new_line)}\\1/")
    expected_old = q(f"{edit.path}: expected exactly one line: {edit.old_line}")
    expected_new = q(f"{edit.path}: the edit did not leave exactly one line: {edit.new_line}")
    return (
        f"cr=$(printf '\\r'); "
        f'count() {{ grep -cxF -e "$1" -e "$1$cr" {path}; }}; '
        f'[ "$(count {old})" = 1 ] || {{ echo {expected_old}; exit 1; }}; '
        f"sed -i {script} {path} && "
        f'[ "$(count {new})" = 1 ] && [ "$(count {old})" = 0 ] || '
        f"{{ echo {expected_new}; exit 1; }}"
    )


def build_command(env: Env) -> str:
    return (
        f"cd {q(port_dir(env) + '/src')} && start=$(date +%s) && make clean && make all -j2 && "
        '{ [ -f ../bin/ageland ] && [ "$(stat -c %Y ../bin/ageland)" -ge "$start" ] || '
        "{ echo 'make finished but ../bin/ageland was not rebuilt'; exit 1; }; }"
    )


def restart_command(env: Env) -> str:
    """Restarts the env's service through sudo. Never changes the owner or mode of any file."""
    if env.restart_service is None:
        raise DeployError(f"{env.name} has no service to restart")
    return f"sudo systemctl restart {q(env.restart_service)}"


def revert_remote_command(env: Env) -> str:
    """The `revert` subcommand's remote step: refuse without a backup, revert, then check the relink."""
    base = port_dir(env)
    missing = q(f"no backup at {base}/src/backup; nothing to revert to")
    stale = q("the revert finished but ../bin/ageland was not relinked")
    return (
        f"{outside_links_command(env)}; "
        f"cd {q(base + '/src')} && {{ [ -d backup ] || {{ echo {missing}; exit 1; }}; }} && start=$(date +%s) && "
        f"{revert_command(env)} && "
        '{ [ -f ../bin/ageland ] && [ "$(stat -c %Y ../bin/ageland)" -ge "$start" ] || '
        f"{{ echo {stale}; exit 1; }}; }}"
    )


def revert_command(env: Env) -> str:
    base = port_dir(env)
    text_dir = q(f"{base}/{HELP_DIR}")
    marker = q(f"{base}/src/{DEPLOY_MARKER}")
    return " && ".join([
        f"cd {q(base + '/src')}",
        # No bare glob, so an empty backup/lib-text is fine.
        f"find backup/lib-text -mindepth 1 -maxdepth 1 -exec cp -p -t {text_dir} {{}} +",
        "find backup -mindepth 1 -maxdepth 1 ! -name lib-text -exec cp -rp -t . {} +",
        # Force make to relink even when ../bin/ageland is newer than the restored objects.
        "find . \\( -path ./backup -o -path ./backup.new \\) -prune -o -type f -name '*.o' -exec touch {} +",
        "make all -j2",
        f"rm -f {marker}",
    ])


# ---------------------------------------------------------------------------------------------
# World backup (--world-backup)
# ---------------------------------------------------------------------------------------------


def world_backup_name(day: datetime.date, existing: Iterable[str]) -> str:
    """rots_world_YY_MM_DD.tar.gz, or _2, _3... when that name (or its .partial) is taken."""
    taken = set(existing)
    stem = f"rots_world_{day:%y_%m_%d}"
    name, count = f"{stem}.tar.gz", 1
    while name in taken or f"{name}.partial" in taken:
        count += 1
        name = f"{stem}_{count}.tar.gz"
    return name


def _world_backup_day(name: str) -> Optional[datetime.date]:
    match = WORLD_BACKUP_PATTERN.fullmatch(name)
    if not match:
        return None
    try:
        return datetime.date(2000 + int(match[1]), int(match[2]), int(match[3]))
    except ValueError:
        return None


def world_backups_to_prune(names: Iterable[str], keep_days: int = WORLD_BACKUP_KEEP_DAYS,
                           protect: Optional[str] = None) -> List[str]:
    """The world backups dated before the keep_days newest backup dates.

    A day counts once however many backups it has, so a day of several deploys never pushes an
    earlier day out. Names that are not exactly a world backup's are never returned, nor is protect.
    """
    if keep_days < 1:
        raise ValueError("keep_days must be at least 1")
    dated = [(day, name) for name in names if (day := _world_backup_day(name)) is not None]
    kept = set(sorted({day for day, _ in dated}, reverse=True)[:keep_days])
    return sorted(name for day, name in dated if day not in kept and name != protect)


def _check_world_backup_name(name: str) -> str:
    if not WORLD_BACKUP_PATTERN.fullmatch(name):
        raise DeployError(f"not a world backup name: {name!r}")
    return name


def world_backup_path(env: Env, name: str) -> str:
    return f"{port_dir(env)}/{WORLD_BACKUP_DIR}/{_check_world_backup_name(name)}"


def _world_free_space_check(env: Env) -> str:
    """Shell that fails, saying so, unless the free space covers the data folders uncompressed.

    The ssh user cannot read every folder (lib/accounts/* is root's, mode 2770), so du's exit 1 with a
    total only warns that the size may be low; tar runs as root and compresses, so the margin is wide.
    """
    base = port_dir(env)
    data = " ".join(q(f"{base}/lib/{sub}") for sub in WORLD_DIRS)
    return (
        f"sizes=$(du -sck {data} 2>/dev/null); s=$?; "
        '[ "$s" -le 1 ] && [ -n "$sizes" ] || { echo "world backup: du could not measure the data folders"; exit 1; }; '
        '[ "$s" = 0 ] || echo "world backup: warning: du could not read some data folders, so their size may be low"; '
        """need=$(printf '%s\\n' "$sizes" | awk 'END {print $1}'); """
        f"avail=$(df -Pk {q(base)} | awk 'NR == 2 {{print $4}}'); "
        '[ "$avail" -gt "$need" ] 2>/dev/null || '
        '{ echo "world backup: not enough free space: the data is ${need} KB, ${avail} KB free"; exit 1; }'
    )


def _world_backup_cd(env: Env, create: bool = False) -> str:
    """Shell that enters the backup folder and fails unless it is the real one and owned by the ssh user.

    Group members can rename folders in the port dir, so it goes one checked folder at a time (making
    deploy/ inside the checked backups/ when create is set), and everything after it uses the current
    folder and relative names, never the full path again.
    """
    parent, _, leaf = WORLD_BACKUP_DIR.rpartition("/")
    make = f"{{ [ -L {leaf} ] || mkdir {leaf} 2>/dev/null || [ -d {leaf} ]; }} && " if create else ""
    return (
        f"cd {q(port_dir(env))} && real=$(pwd -P) && cd {parent} && "
        f'[ "$(pwd -P)" = "$real/{parent}" ] && {make}cd {leaf} && '
        f'[ "$(pwd -P)" = "$real/{WORLD_BACKUP_DIR}" ] && [ -O . ]'
    )


def world_backup_check_command(env: Env) -> str:
    """Step 3 with --world-backup: refuses before anything changes when the backup could not be made.

    The data folders must be real folders (tar would store a symlink, not the data), the backup folder
    must not be reached through a symlink, and the free space must cover the data uncompressed.
    backups/ must already exist; backups/deploy is made in step 9.
    """
    base = port_dir(env)
    data = " ".join(q(f"{base}/lib/{sub}") for sub in WORLD_DIRS)
    return (
        f"b={q(base + '/backups')}; t={q(f'{base}/{WORLD_BACKUP_DIR}')}; "
        f'for d in {data}; do [ -d "$d" ] && [ ! -L "$d" ] || '
        '{ echo "world backup: $d is missing or a symlink"; exit 1; }; done; '
        'for d in "$b" "$t"; do [ ! -L "$d" ] || { echo "world backup: $d is a symlink; refusing to write through it"; '
        'exit 1; }; [ ! -e "$d" ] || [ -d "$d" ] || { echo "world backup: $d is not a directory"; exit 1; }; done; '
        'if [ -d "$t" ]; then [ -O "$t" ] && [ -w "$t" ] || '
        '{ echo "world backup: $t is not owned and writable by $(id -un)"; exit 1; }; '
        'else [ -d "$b" ] && [ -w "$b" ] || { echo "world backup: cannot create $t"; exit 1; }; fi; '
        + _world_free_space_check(env)
    )


def world_backup_list_command(env: Env) -> str:
    """Prints the name of everything in the backup folder, one per line; nothing if it does not exist."""
    folder = q(f"{port_dir(env)}/{WORLD_BACKUP_DIR}")
    return f"[ ! -d {folder} ] || find {folder} -mindepth 1 -maxdepth 1 -printf '%f\\n'"


def world_backup_command(env: Env, name: str, settle_seconds: int = WORLD_START_SETTLE_SECONDS) -> str:
    """Stop the service, tar the game data, check the archive, start the service.

    Runs on a tty so sudo asks for its password once, with sudo -v, before anything is stopped or
    written; Ctrl-C there exits WORLD_BACKUP_NOT_STOPPED. As the ssh user it then enters the backup
    folder (made private: mode 700, checked to be the real folder and its own) and from there uses
    only relative names, so a group member renaming folders cannot redirect what root writes. It
    creates the empty .partial under umask 077, so root's tar only refills a file the ssh user owns,
    mode 600. Once sudo has its password, both shells ignore HUP, INT, TERM, PIPE and the stop signals, so a
    lost connection or a stray key cannot leave the game down halfway. Root checks the folder again
    before stopping. A failed backup leaves the game stopped; tar's exit 1 (a file changed while it was
    read) only warns when the archive checks out. Exit statuses: 0, WORLD_BACKUP_NOT_STOPPED,
    _STOP_FAILED, _FAILED, _START_FAILED; anything else is unknown.
    """
    if env.restart_service is None:
        raise DeployError(f"{env.name} has no service to stop and start")
    service = env.restart_service
    path = world_backup_path(env, name)
    final, part = q(f"./{name}"), q(f"./{name}.partial")
    dirs = " ".join(q(sub) for sub in WORLD_DIRS)
    not_stopped = WORLD_BACKUP_NOT_STOPPED
    # PIPE too: without a pty (ssh -t with stdin not a terminal) a lost connection is a closed pipe.
    ignore = "trap '' HUP INT TERM PIPE TSTP TTIN TTOU"

    def say(text: str) -> str:
        return f"say {q(text)}"

    root = "; ".join([
        ignore,
        # Writing to a closed terminal must not end the script.
        "say() { printf '%s\\n' \"$*\" 2>/dev/null || true; }",
        f'[ "$(pwd -P)" = "$1" ] && [ "$(stat -c %u:%a .)" = "$SUDO_UID:700" ] && [ -f {part} ] && '
        f"[ ! -L {part} ] && [ ! -s {part} ] && [ ! -e {final} ] && [ ! -L {final} ] || "
        f"{{ {say('world backup: the backup folder changed before the stop; nothing was stopped.')}; "
        f"exit {not_stopped}; }}",
        say(f"Stopping {service}."),
        f"systemctl stop {q(service)} || {{ rm -f {part}; {say('systemctl stop failed; no backup was made.')}; "
        f"exit {WORLD_BACKUP_STOP_FAILED}; }}",
        say(f"Backing up the world to {path}."),
        f"tar -czf - -C {q(port_dir(env) + '/lib')} {dirs} > {part}; s=$?",
        f'if [ "$s" -le 1 ] && tar -tzf {part} > /dev/null && mv {part} {final}; then '
        f'[ "$s" = 0 ] || {say("warning: tar said a file changed while it was read; the archive checks out.")}; '
        f"else rm -f {part}; {say(f'The world backup failed: {service} is left STOPPED.')}; "
        f"exit {WORLD_BACKUP_FAILED}; fi",
        say(f"Starting {service}."),
        f"systemctl start {q(service)} && sleep {int(settle_seconds)} && systemctl is-active --quiet {q(service)} || "
        f"{{ {say(f'{service} did not start.')}; exit {WORLD_BACKUP_START_FAILED}; }}",
        say(f"World backup: {path}"),
    ])
    return "; ".join([
        f"{_world_backup_cd(env, create=True)} && chmod 700 . && chmod g-s . || "
        f"{{ echo {q('world backup: the backup folder is not a private folder of the ssh user')}; exit {not_stopped}; }}",
        f"[ ! -e {final} ] && [ ! -L {final} ] && [ ! -e {part} ] && [ ! -L {part} ] || "
        f"{{ echo {q(f'world backup: {name} or its .partial already exists')}; exit {not_stopped}; }}",
        f"( {_world_free_space_check(env)} ) || exit {not_stopped}",
        # Ctrl-C or a hangup at the password prompt: nothing was stopped or written.
        f"trap 'exit {not_stopped}' HUP INT TERM",
        f"sudo -v || exit {not_stopped}",
        ignore,
        f"( umask 077 && set -C && : > {part} ) || exit {not_stopped}",
        f'sudo sh -c {q(root)} sh "$(pwd -P)"',
    ])


def world_backup_prune_command(env: Env, names: Sequence[str]) -> str:
    """Removes the given world backups from the backup folder, and nothing else."""
    for name in names:
        _check_world_backup_name(name)
    return (f"{_world_backup_cd(env)} || {{ echo {q('world backup: the backup folder is not the real one owned by the ssh user')}; "
            "exit 1; }; rm -f -- " + " ".join(q(f"./{name}") for name in names))


def world_backup_failure(env: Env, path: str, status: int) -> str:
    """What a failed world_backup_command left behind, from its exit status."""
    service = env.restart_service
    if status == WORLD_BACKUP_NOT_STOPPED:
        return (f"the world backup did not run (sudo was refused or interrupted, {path} or its .partial already "
                "exists, the backup folder is not the ssh user's private folder, or there is not enough free space), "
                f"so {service} was not stopped and still runs the old build. To run the new one without a "
                f"backup: sudo systemctl restart {service}")
    if status == WORLD_BACKUP_STOP_FAILED:
        return (f"systemctl stop {service} failed and no backup was made; "
                f"check whether the game is running: systemctl status {service}")
    if status == WORLD_BACKUP_FAILED:
        return (f"the world backup failed, so {service} is STOPPED and was not started again. Fix the backup "
                f"and start it, or start it without one: sudo systemctl start {service}")
    if status == WORLD_BACKUP_START_FAILED:
        return (f"the world backup is at {path}, but {service} did not start (or stopped within "
                f"{WORLD_START_SETTLE_SECONDS} seconds). Check: systemctl status {service}, and the game log")
    if status == SSH_CONNECTION_LOST:
        folder = f"{port_dir(env)}/{WORLD_BACKUP_DIR}"
        return (f"ssh failed or lost the connection (status 255) during the stop, world backup and start. If the "
                f"root part had already started on the server (sudo had its password), it carries on without the "
                f"connection: it finishes the backup and starts {service}, or leaves {service} STOPPED if the "
                f"backup fails. If not, nothing was stopped and the old build still runs. Do NOT start or restart "
                f"{service} by hand while {path}.partial exists: root is still writing the backup. In a minute, "
                f"check: ls -l {folder} (the finished backup is {path}), and systemctl status {service}. "
                f"If the .partial stays and pgrep -a tar shows no tar: an empty one is a leftover from a run "
                f"that never stopped the game, safe to delete; a non-empty one means the backup died and "
                f"{service} may be STOPPED: check systemctl status {service}.")
    return (f"the stop, world backup and start ended with status {status}, so the game's state is unknown. "
            f"Check: systemctl status {service}, and {port_dir(env)}/{WORLD_BACKUP_DIR}")


# ---------------------------------------------------------------------------------------------
# Running commands
# ---------------------------------------------------------------------------------------------


def run_command(args: Sequence[str], what: str, capture: bool = False, env: Optional[dict] = None) -> str:
    result = subprocess.run(list(args), text=True, capture_output=capture, env=env)
    if result.returncode != 0:
        detail = (result.stdout + result.stderr).strip() if capture else ""
        raise CommandError(f"{what} exited with status {result.returncode}" + (f": {detail}" if detail else ""),
                           result.returncode)
    return result.stdout if capture else ""


class SshRunner:
    """Runs the remote steps over one OpenSSH master connection, so the password is asked once."""

    def __init__(self, server: Server, work_dir: Path, password: Optional[str] = None):
        self.server = server
        self.work_dir = work_dir
        self.socket = work_dir / "ssh-master"
        self.password = password
        self.askpass = work_dir / "askpass"
        self.connected = False

    def connect_args(self) -> List[str]:
        # With a given password, one try: ssh would otherwise resend a wrong one to the server three times.
        prompts = ["-o", "NumberOfPasswordPrompts=1"] if self.password is not None else []
        return ["ssh", "-M", "-S", str(self.socket), *prompts, "-fN", "-p", str(self.server.port), self.server.login]

    def connect_env(self) -> Optional[dict]:
        """The environment for the master connection: None (inherit) unless a password was given."""
        if self.password is None:
            return None
        return {**os.environ, "SSH_ASKPASS": str(self.askpass), "SSH_ASKPASS_REQUIRE": "force",
                PASSWORD_ENV: self.password}

    def remote_args(self, command: str, tty: bool = False) -> List[str]:
        return ["ssh", "-S", str(self.socket), *(["-t"] if tty else []), "-p", str(self.server.port),
                self.server.login, "sh -c " + shlex.quote(command)]

    def sftp_args(self, batch_path: Path) -> List[str]:
        return ["sftp", "-o", f"ControlPath={self.socket}", "-P", str(self.server.port), "-b", str(batch_path),
                self.server.login]

    def close_args(self) -> List[str]:
        return ["ssh", "-S", str(self.socket), "-O", "exit", "-p", str(self.server.port), self.server.login]

    def connect(self) -> None:
        if self.password is not None:
            # The helper only reads the password from its environment, so the file holds no secret.
            self.askpass.write_text(f"#!/bin/sh\nprintf '%s\\n' \"${PASSWORD_ENV}\"\n")
            self.askpass.chmod(0o700)
        run_command(self.connect_args(), "ssh connection", env=self.connect_env())
        self.connected = True

    def remote(self, command: str, capture: bool = False, tty: bool = False) -> str:
        return run_command(self.remote_args(command, tty), "remote command", capture=capture)

    def sftp(self, batch: str) -> None:
        batch_path = self.work_dir / "upload.sftp"
        batch_path.write_text(batch)
        run_command(self.sftp_args(batch_path), "sftp upload")

    def close(self) -> None:
        if self.connected:
            subprocess.run(self.close_args(), capture_output=True)
            self.connected = False


# ---------------------------------------------------------------------------------------------
# The deploy
# ---------------------------------------------------------------------------------------------

STEP_TITLES = {
    1: "pull and check",
    2: "connect",
    3: "pre-check",
    4: "backup",
    5: "upload",
    6: "source edits",
    7: "build",
    8: "tag",
    9: "restart",
    10: "prune world backups",
}
WORLD_BACKUP_STEP_TITLE = "stop, world backup, start"


def paint(text: str, color: str, enabled: bool) -> str:
    return f"\033[{color}m{text}\033[0m" if enabled else text


def banner(env: Env, server: Server, sha: str, subject: str, help_names: Sequence[str], color: bool,
           ref: Optional[str] = None) -> str:
    edits = "; ".join(f"{e.path}: {e.old_line!r} -> {e.new_line!r}" for e in env.source_edits) or "none"
    return "\n".join([
        f"Deploying to: {paint(env.name, env.color, color)}  ->  "
        f"{server.login}:/rots/{paint(env.dir_name, env.color, color)}",
        f"Commit:       {sha[:7]} {subject}" + (f"  (from --ref {ref})" if ref else ""),
        f"Source edits: {edits}",
        f"Help files:   {', '.join(help_names)}",
    ])


def failure_report(env: Env, step: int, detail: str, color: bool, server: Optional[Server] = None,
                   restart: bool = False, world_backup: Optional[str] = None) -> str:
    """world_backup is the planned backup's path when --world-backup was given."""
    title = WORLD_BACKUP_STEP_TITLE if step == 9 and world_backup else STEP_TITLES[step]
    lines = [paint(f"FAILED at step {step} ({title}): {detail}", BOLD_RED, color)]
    if step <= 4:
        # Step 3's sudo chown may have changed ownership, so "unchanged" only promises contents.
        lines.append("Nothing was uploaded; the source and help file contents on the server are unchanged.")
    elif step == 8:
        lines.append("The upload and build finished; only the local tag failed.")
        if restart and world_backup:
            lines.append("The port was not restarted and the world was not backed up. On the server, "
                         f"{restart_command(env)} runs the new build WITHOUT a world backup; for one, stop "
                         f"{env.restart_service}, back up lib/, then start it (docs: step 9 of the deploy design).")
        elif restart:
            lines.append(f"The port was not restarted; on the server: {restart_command(env)}")
    elif step == 9 and world_backup:
        lines.append("The upload, build and tag finished.")
        if detail == "interrupted":
            lines.append(f"If sudo already had its password, the script on the server ignores the lost connection "
                         f"and carries on; if not, nothing was stopped. In a minute, check: "
                         f"systemctl status {env.restart_service}, and {world_backup}")
    elif step == 10:
        lines.append("The deploy, world backup and start finished; only removing old world backups did not.")
    elif step == 9:
        lines.append("The upload, build and tag finished; only the restart failed.")
        lines.append(f"Check the port, and restart it on the server: {restart_command(env)}")
    elif env.backup:
        if server is not None:
            lines.append(f"To revert: scripts/deploy.py revert {env.name} {server.login} {server.port}")
            lines.append(f"  or on the server: {revert_command(env)}")
        else:
            lines.append(f"To revert: {revert_command(env)}")
        lines.append(f"The next deploy will refuse to run until this one is reverted, because "
                      f"{port_dir(env)}/src/{DEPLOY_MARKER} is present.")
    else:
        lines.append(f"{env.name} keeps no backup; to revert, deploy the previous commit.")
    if step == 7:
        lines.append("../bin/ageland may have been moved to ../bin/ageland~ by the link step; "
                      "do not restart the port until a build (or the revert) succeeds.")
        if detail == "interrupted":
            lines.append("The remote make may still be running; wait for it to finish before reverting.")
    return "\n".join(lines)


def dry_run_plan(env: Env, server: Server, repo: Path, help_names: Sequence[str], restart: bool = False,
                 tag_remote: str = TAG_REMOTE, password: bool = False, ref: Optional[str] = None,
                 world_backup: Optional[str] = None) -> str:
    """world_backup is the backup's name when --world-backup was given."""
    # A placeholder, never the real password: the plan is printed.
    shell = SshRunner(server, Path(SOCKET_PARENT) / "rots-deploy-XXXXXX", password="" if password else None)

    def ssh(command: str, tty: bool = False) -> str:
        return "  " + shlex.join(shell.remote_args(command, tty))

    lines = ["Dry run: nothing below is executed.", f"== 1. {STEP_TITLES[1]}"]
    if ref:
        lines.append(f"  would deploy --ref {ref} from a temporary worktree (the commit shown above); "
                     "the checkout is not pulled")
    else:
        lines.append(f"  would run 'git pull --ff-only' when the checkout is on {DEPLOY_BRANCH!r}; "
                     "the commit shown above is the checkout before that pull.")
    lines += [f"== 2. {STEP_TITLES[2]}", "  " + shlex.join(shell.connect_args())]
    if password:
        lines.append(f"  with the --password value sent through SSH_ASKPASS ({PASSWORD_ENV}), not typed")
    step3 = [f"== 3. {STEP_TITLES[3]}", ssh(missing_dirs_command(env)), ssh(outside_links_command(env))]
    if env.backup:
        step3.append(ssh(unfinished_deploy_command(env, server)))
    step3 += [ssh(unwritable_command(env, help_names)),
              "  only if something is unwritable, then re-check:",
              ssh(chown_command(env, server.user, help_names), tty=True)]
    if world_backup:
        step3 += ["  with --world-backup:", ssh(world_backup_check_command(env)),
                  ssh(world_backup_list_command(env)),
                  f"  then picks the backup's name: {world_backup} unless that is taken (then _2, _3...)"]
    lines += step3
    lines += [f"== 4. {STEP_TITLES[4]}",
              ssh(backup_command(env, help_names)) if env.backup else "  skipped: this env keeps no backup"]
    step5 = [f"== 5. {STEP_TITLES[5]}"]
    if env.backup:
        step5.append(ssh(mark_deploy_started_command(env)))
    step5 += ["  " + shlex.join(shell.sftp_args(shell.work_dir / "upload.sftp")), "  batch file:"]
    lines += step5
    lines += ["    " + line for line in sftp_batch(env, repo, help_names, shell.work_dir / COMMIT_HEADER).splitlines()]
    lines += [f"== 6. {STEP_TITLES[6]}"] + ([ssh(source_edit_command(env, e)) for e in env.source_edits] or ["  none"])
    step7 = [f"== 7. {STEP_TITLES[7]}", ssh(build_command(env))]
    if env.backup:
        step7.append(ssh(mark_deploy_finished_command(env)))
    lines += step7
    lines += [f"== 8. {STEP_TITLES[8]}"]
    if env.tag_prefix:
        name = f"{env.tag_prefix}YYYY-MM-DD[-N]"
        lines += ["  " + shlex.join(["git", *fetch_tags_args(tag_remote, env.tag_prefix)]),
                  f"  git tag -a {name} <sha>",
                  "  git " + " ".join(push_tag_args(tag_remote, name))]
    else:
        lines += ["  none: test target"]
    if world_backup:
        lines += [f"== 9. {WORLD_BACKUP_STEP_TITLE}", ssh(world_backup_command(env, world_backup), tty=True),
                  f"== 10. {STEP_TITLES[10]}", ssh(world_backup_list_command(env)),
                  f"  then, over ssh: enter {port_dir(env)}/{WORLD_BACKUP_DIR} (checked to be the real folder and the "
                  f"ssh user's, as in step 9) and rm -f -- ./<each backup dated before the {WORLD_BACKUP_KEEP_DAYS} "
                  "newest backup dates>",
                  f"  keeps the {WORLD_BACKUP_KEEP_DAYS} newest backup days whole, however many backups each has; "
                  "touches no other file"]
    else:
        lines += [f"== 9. {STEP_TITLES[9]}",
                  ssh(restart_command(env), tty=True) if restart else "  none: --restart not given"]
    lines += ["== close", "  " + shlex.join(shell.close_args())]
    return "\n".join(lines)


def _lines(output: str) -> List[str]:
    return [line for line in output.splitlines() if line.strip()]


def deploy(env: Env, server: Server, checkout, runner, *, dry_run: bool, restart: bool = False,
           world_backup: bool = False, color: bool = False,
           out: Callable[[str], None] = lambda line: print(line, flush=True),
           today: Optional[datetime.date] = None) -> int:
    """Run the deploy steps in order and return the process exit status.

    world_backup (which needs restart) replaces the plain restart with world_backup_command, then
    prunes old world backups.
    """
    if world_backup and not restart:
        raise ValueError("world_backup needs restart")
    step = 1
    tag = None
    tag_pushed = False
    day = today or datetime.date.today()
    backup_name = world_backup_name(day, []) if world_backup else None
    backup_path = world_backup_path(env, backup_name) if backup_name else None

    def begin(number: int) -> None:
        nonlocal step
        step = number
        title = WORLD_BACKUP_STEP_TITLE if number == 9 and world_backup else STEP_TITLES[number]
        out(paint(f"== {number}. {title}", CYAN, color))

    try:
        begin(1)
        for warning in checkout.prepare(env, dry_run):
            out(paint(f"warning: {warning}", YELLOW, color))
        sha, subject = checkout.head()
        help_names = checkout.help_files()
        problems = checkout.help_problems()
        if problems:
            raise DeployError("these help files would break in-game help:\n  " + "\n  ".join(problems))
        out(banner(env, server, sha, subject, help_names, color, checkout.ref))
        if dry_run:
            out(dry_run_plan(env, server, checkout.repo, help_names, restart, checkout.tag_remote,
                             password=runner.password is not None, ref=checkout.ref, world_backup=backup_name))
            return 0

        begin(2)
        runner.connect()

        begin(3)
        runner.remote(missing_dirs_command(env))
        runner.remote(outside_links_command(env))
        if env.backup:
            runner.remote(unfinished_deploy_command(env, server))
        unwritable = _lines(runner.remote(unwritable_command(env, help_names), capture=True))
        if unwritable:
            out(f"Not writable by {server.user}:\n  " + "\n  ".join(unwritable))
            out("Fixing ownership with sudo chown; sudo may ask for a password.")
            runner.remote(chown_command(env, server.user, help_names), tty=True)
            unwritable = _lines(runner.remote(unwritable_command(env, help_names), capture=True))
            if unwritable:
                raise DeployError("still not writable after chown:\n  " + "\n  ".join(unwritable))
        if world_backup:
            runner.remote(world_backup_check_command(env))
            backup_name = world_backup_name(day, _lines(runner.remote(world_backup_list_command(env), capture=True)))
            backup_path = world_backup_path(env, backup_name)
            out(f"The world backup will be {backup_path}.")

        begin(4)
        if env.backup:
            runner.remote(backup_command(env, help_names))
        else:
            out(f"{env.name} keeps no backup; skipping.")

        begin(5)
        if env.backup:
            runner.remote(mark_deploy_started_command(env))
        commit_header = write_commit_header(runner.work_dir, sha)
        runner.sftp(sftp_batch(env, checkout.repo, help_names, commit_header))

        begin(6)
        if not env.source_edits:
            out("none")
        for edit in env.source_edits:
            runner.remote(source_edit_command(env, edit))

        begin(7)
        runner.remote(build_command(env))
        if env.backup:
            runner.remote(mark_deploy_finished_command(env))

        begin(8)
        if env.tag_prefix:
            # The deploy is already built, so a failed fetch or push only warns: the restart still runs.
            try:
                checkout.fetch_tags(env.tag_prefix)
            except DeployError as error:
                out(paint(f"warning: could not fetch {env.tag_prefix}* tags from the main repo, so this tag's name "
                          f"may already be taken there: {error}", YELLOW, color))
            tag = checkout.create_tag(env, sha, help_names, day)
            out(f"Tagged {sha[:7]} as {tag}.")
            try:
                checkout.push_tag(tag)
                tag_pushed = True
                out(f"Pushed tag {tag} to the main repo.")
            except DeployError as error:
                out(paint(f"warning: tag {tag} was not pushed: {error}\n  To push it by hand: "
                          + shlex.join(["git", *push_tag_args(checkout.tag_remote, tag)]), YELLOW, color))
        else:
            out(f"{env.name} is a test target; no tag.")

        begin(9)
        if world_backup:
            out(f"Stopping {env.restart_service}, backing up the world, then starting it; sudo may ask for a "
                "password. Once sudo has its password, Ctrl-C or a lost connection no longer stops the script "
                "on the server.")
            try:
                runner.remote(world_backup_command(env, backup_name), tty=True)
            except CommandError as error:
                raise DeployError(world_backup_failure(env, backup_path, error.status)) from error

            begin(10)
            try:
                old = world_backups_to_prune(_lines(runner.remote(world_backup_list_command(env), capture=True)),
                                             protect=backup_name)
                if old:
                    runner.remote(world_backup_prune_command(env, old))
                    out(f"Removed {len(old)} world backup(s) from before the {WORLD_BACKUP_KEEP_DAYS} newest backup "
                        "days: " + ", ".join(old))
                else:
                    out(f"none: no world backup is older than the {WORLD_BACKUP_KEEP_DAYS} newest backup days")
            except DeployError as error:
                out(paint(f"warning: old world backups were not removed: {error}", YELLOW, color))
        elif restart:
            out("Restarting the port with sudo; sudo may ask for a password.")
            runner.remote(restart_command(env), tty=True)
        else:
            out("none: --restart not given")
    except DeployError as error:
        out(failure_report(env, step, str(error), color, server, restart, backup_path))
        return 1
    except KeyboardInterrupt:
        out(failure_report(env, step, "interrupted", color, server, restart, backup_path))
        return 130
    except Exception as error:
        out(failure_report(env, step, f"unexpected error: {error!r}", color, server, restart, backup_path))
        raise
    finally:
        runner.close()

    tag_note = "" if not tag else f" Tag: {tag}." if tag_pushed else f" Tag: {tag} (local only; the push failed)."
    out(paint(f"Deployed {sha[:7]} to {env.name}.", GREEN, color) + tag_note
        + (f" Restarted {env.restart_service} after a world backup to {backup_path}." if world_backup
           else f" Restarted {env.restart_service}." if restart else " Restart the port to run the new build."))
    return 0


def revert(env: Env, server: Server, runner, *, color: bool = False,
           out: Callable[[str], None] = lambda line: print(line, flush=True)) -> int:
    """Put an env back to its src/backup (the state before its last deploy) and relink."""
    if not env.backup:
        out(paint(f"{env.name} keeps no backup; to revert, deploy the previous commit.", BOLD_RED, color))
        return 1
    out(f"Reverting: {paint(env.name, env.color, color)}  ->  "
        f"{server.login}:/rots/{paint(env.dir_name, env.color, color)}")
    try:
        runner.connect()
        runner.remote(revert_remote_command(env))
    except DeployError as error:
        out(paint(f"FAILED revert: {error}", BOLD_RED, color))
        return 1
    except KeyboardInterrupt:
        out(paint("FAILED revert: interrupted; the remote make may still be running.", BOLD_RED, color))
        return 130
    finally:
        runner.close()
    out(paint(f"Reverted {env.name} to src/backup and relinked bin/ageland. Restart the port to run it.",
              GREEN, color))
    return 0


def interrupt(number: int, frame) -> None:
    """SIGTERM and SIGHUP stop a deploy or revert like Ctrl-C, so its failure report and cleanup still run."""
    raise KeyboardInterrupt


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    env = ENVS[args.env]
    if not env.deployable:
        allowed = ", ".join(name for name, candidate in ENVS.items() if candidate.deployable)
        parser.error(f"{env.name} cannot be deployed or reverted for now; only {allowed} can")
    restart = args.command == "deploy" and args.restart
    if restart and env.restart_service is None:
        parser.error(f"--restart is not available for {env.name}, which has no service to restart")
    world_backup = args.command == "deploy" and args.world_backup
    if world_backup and not restart:
        parser.error("--world-backup needs --restart: it stops and starts the service around the backup")
    user, host = args.login
    server = Server(user, host, args.port)
    color = sys.stdout.isatty() and "NO_COLOR" not in os.environ
    with tempfile.TemporaryDirectory(prefix="rots-deploy-", dir=SOCKET_PARENT) as work_dir:
        runner = SshRunner(server, Path(work_dir), args.password)
        checkout = Checkout(REPO_ROOT, ref=getattr(args, "ref", None), work_dir=Path(work_dir))
        previous = {number: signal.signal(number, interrupt) for number in (signal.SIGTERM, signal.SIGHUP)}
        try:
            if args.command == "revert":
                return revert(env, server, runner, color=color)
            return deploy(env, server, checkout, runner, dry_run=args.dry_run, restart=restart,
                          world_backup=world_backup, color=color)
        finally:
            for number, handler in previous.items():
                signal.signal(number, handler)
            warning = checkout.close()
            if warning:
                try:
                    print(paint(f"warning: {warning}", YELLOW, color), file=sys.stderr, flush=True)
                except OSError:
                    pass  # the terminal is gone (SIGHUP); the worktree is still left for the next run to clear


if __name__ == "__main__":
    sys.exit(main())
