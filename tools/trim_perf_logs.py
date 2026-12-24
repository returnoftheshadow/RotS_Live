#!/usr/bin/env python3
"""Remove old lines from the performance timer's two files on one port.

    trim_perf_logs.py <port folder>                     show what would be removed; changes nothing
    trim_perf_logs.py <port folder> --apply             remove it
    trim_perf_logs.py <port folder> --days 180 --apply  keep another number of days (90 unless given)

Only lib/perf_history and lib/perf_log are touched. Run it as root or as the account that owns them, and
not within two minutes of the top of the hour, when the game adds its hourly row.
See docs/systems/performance-timer.md.
"""

import argparse
import datetime
import os
import stat
import sys
import tempfile
from pathlib import Path
from typing import List, Optional, Sequence


DEFAULT_DAYS = 90
# A problem may be reported weeks after it happened, so a month is always kept.
LEAST_DAYS = 31
# Minutes on each side of the hour in which nothing is removed.
HOUR_MARGIN_MINUTES = 2
# Both files start a line with a date and time; the seconds, which only one has, are not needed.
DATE_LENGTH = len("2026-12-22 05:00")


class TrimError(Exception):
    """A file was left as it was; the text says why."""


def line_date(line: bytes) -> Optional[datetime.datetime]:
    """When a line was written, or None for the header or a damaged line."""
    try:
        return datetime.datetime.strptime(line[:DATE_LENGTH].decode("ascii"), "%Y-%m-%d %H:%M")
    except ValueError:
        return None


def kept_lines(lines: Sequence[bytes], oldest: datetime.datetime) -> List[bytes]:
    """The lines from `oldest` on, with the header and any line whose date cannot be read."""
    dates = [line_date(line) for line in lines]
    return [line for line, when in zip(lines, dates) if when is None or when >= oldest]


def replace_file(path: Path, content: bytes, before: os.stat_result) -> None:
    """Swap in `content` with the same owner and mode, unless the file changed since `before`."""
    descriptor, name = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    try:
        with os.fdopen(descriptor, "wb") as new_file:
            new_file.write(content)
            new_file.flush()
            # The game must still be able to add to the file, so a new owner is not acceptable.
            os.chown(name, before.st_uid, before.st_gid)
            os.chmod(name, stat.S_IMODE(before.st_mode))
            os.fsync(new_file.fileno())
        after = path.lstat()
        if (after.st_ino, after.st_size, after.st_mtime_ns) != (before.st_ino, before.st_size, before.st_mtime_ns):
            raise TrimError("it changed meanwhile; run this again")
        os.replace(name, path)
    except BaseException:
        os.unlink(name)
        raise


def trim_file(path: Path, oldest: datetime.datetime, apply: bool) -> str:
    """Trim one file, or only count with `apply` False; returns what to tell the user."""
    before = path.lstat()
    if not stat.S_ISREG(before.st_mode):
        raise TrimError("it is not a plain file")
    lines = path.read_bytes().splitlines(keepends=True)
    kept = kept_lines(lines, oldest)
    removed = len(lines) - len(kept)
    if apply and removed:
        replace_file(path, b"".join(kept), before)
    return f"{'removed' if apply else 'would remove'} {removed} of {len(lines)} lines"


def parse_arguments(arguments: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("port_folder", type=Path, help="the port's folder, which holds lib/ and log/")
    parser.add_argument("--days", type=int, default=DEFAULT_DAYS, help=f"days to keep, {LEAST_DAYS} or more")
    parser.add_argument("--apply", action="store_true", help="remove the lines instead of only counting them")
    options = parser.parse_args(arguments)
    if options.days < LEAST_DAYS:
        parser.error(f"--days must be {LEAST_DAYS} or more")
    return options


def main(arguments: Sequence[str], now: Optional[datetime.datetime] = None) -> int:
    options = parse_arguments(arguments)
    now = now or datetime.datetime.now()
    if options.apply and not HOUR_MARGIN_MINUTES <= now.minute < 60 - HOUR_MARGIN_MINUTES:
        print("Too close to the top of the hour, when the game writes; nothing was changed.", file=sys.stderr)
        return 1

    try:
        oldest = now - datetime.timedelta(days=options.days)
    except OverflowError:
        print("That is more days than the calendar has; nothing was changed.", file=sys.stderr)
        return 1
    found = failed = 0
    for name in ("perf_history", "perf_log"):
        path = options.port_folder / "lib" / name
        try:
            print(f"{path}: {trim_file(path, oldest, options.apply)}")
            found += 1
        except FileNotFoundError:
            print(f"{path}: not there")
        except (OSError, TrimError) as error:
            print(f"{path}: left as it was: {error}", file=sys.stderr)
            failed += 1
    if not found and not failed:
        print(f"{options.port_folder} has no timer files.", file=sys.stderr)
        return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
