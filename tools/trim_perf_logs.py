#!/usr/bin/env python3
"""Remove old lines from the performance timer's two files on one port.

    trim_perf_logs.py <port folder>                     show what would be removed; changes nothing
    trim_perf_logs.py <port folder> --apply             remove it
    trim_perf_logs.py <port folder> --days 180 --apply  keep another number of days (90 unless given)

Only lib/perf_history and log/perf are touched. Run it as root or as the account that owns them, and
not within two minutes of the top of the hour, when the game adds its hourly row.
See docs/systems/performance-timer.md.
"""

import argparse
import datetime
import os
import re
import stat
import sys
import tempfile
from pathlib import Path
from typing import Callable, List, Optional, Sequence


DEFAULT_DAYS = 90
# A problem may be reported weeks after it happened, so a month is always kept.
LEAST_DAYS = 31
# Minutes on each side of the hour in which nothing is removed.
HOUR_MARGIN_MINUTES = 2
# Log lines name no year. A weekday and date fall together again after 5 years at the soonest.
YEARS_TO_TRY = 5
MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")
WEEKDAYS = ("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")
LOG_DATE = re.compile(rb"^(?:\d+, )?([A-Z][a-z]{2}) ([A-Z][a-z]{2}) +(\d{1,2}) (\d\d):(\d\d):(\d\d) ::")


class TrimError(Exception):
    """A file was left as it was; the text says why."""


def history_date(line: bytes, now: datetime.datetime) -> Optional[datetime.datetime]:
    """The hour a history row covers, or None for the header or a damaged row."""
    try:
        return datetime.datetime.strptime(line.split(b"\t")[0].decode("ascii"), "%Y-%m-%d %H:%M")
    except ValueError:
        return None


def log_date(line: bytes, now: datetime.datetime) -> Optional[datetime.datetime]:
    """When a log line was written: the latest year up to `now` in which its date has its weekday."""
    match = LOG_DATE.match(line)
    if match is None:
        return None
    weekday, month = match.group(1).decode(), match.group(2).decode()
    if weekday not in WEEKDAYS or month not in MONTHS:
        return None
    day, hour, minute, second = (int(match.group(index)) for index in range(3, 7))
    for year in range(now.year, now.year - YEARS_TO_TRY, -1):
        try:
            when = datetime.datetime(year, MONTHS.index(month) + 1, day, hour, minute, second)
        except ValueError:
            continue
        # A day of grace, in case the clock was set back.
        if WEEKDAYS[when.weekday()] == weekday and when <= now + datetime.timedelta(days=1):
            return when
    return None


def kept_history(lines: Sequence[bytes], oldest: datetime.datetime, now: datetime.datetime) -> List[bytes]:
    """The rows from `oldest` on, with the header and any row whose date cannot be read."""
    dates = [history_date(line, now) for line in lines]
    return [line for line, when in zip(lines, dates) if when is None or when >= oldest]


def kept_log(lines: Sequence[bytes], oldest: datetime.datetime, now: datetime.datetime) -> List[bytes]:
    """The lines from `oldest` on. A hang line has a time but no date, so a line without one goes with
    the next dated line; with none after it, it is kept."""
    kept = []
    following = None
    for line in reversed(lines):
        following = log_date(line, now) or following
        if following is None or following >= oldest:
            kept.append(line)
    kept.reverse()
    return kept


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


def trim_file(path: Path, keep: Callable[..., List[bytes]], oldest: datetime.datetime, now: datetime.datetime,
              apply: bool) -> str:
    """Trim one file, or only count with `apply` False; returns what to tell the user."""
    before = path.lstat()
    if not stat.S_ISREG(before.st_mode):
        raise TrimError("it is not a plain file")
    lines = path.read_bytes().splitlines(keepends=True)
    kept = keep(lines, oldest, now)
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
    files = ((options.port_folder / "lib" / "perf_history", kept_history),
             (options.port_folder / "log" / "perf", kept_log))
    found = failed = 0
    for path, keep in files:
        try:
            print(f"{path}: {trim_file(path, keep, oldest, now, options.apply)}")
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
