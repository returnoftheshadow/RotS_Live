#!/usr/bin/env python3

import contextlib
import datetime
import importlib.util
import io
import os
import stat
import tempfile
import unittest
from pathlib import Path
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parent / "trim_perf_logs.py"
SPEC = importlib.util.spec_from_file_location("trim_perf_logs", MODULE_PATH)
trim = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(trim)

NOW = datetime.datetime(2026, 12, 20, 10, 30)
HEADER = b"time\tbuild\tminutes\n"


def history_row(when: datetime.datetime) -> bytes:
    return when.strftime("%Y-%m-%d %H:00\t2026-12-12 21:40\t60\n").encode()


def log_line(when: datetime.datetime, text: str = "PERF: slow pulse 101ms") -> bytes:
    return f"{when.ctime()[:19]} :: {text}\n".encode()


def days_ago(days: float) -> datetime.datetime:
    return NOW - datetime.timedelta(days=days)


class TrimTest(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.port = Path(directory.name)
        (self.port / "lib").mkdir()
        (self.port / "log").mkdir()
        self.history = self.port / "lib" / "perf_history"
        self.log = self.port / "log" / "perf"

    def run_trim(self, *arguments: str, now: datetime.datetime = NOW) -> int:
        self.output = io.StringIO()
        with contextlib.redirect_stdout(self.output), contextlib.redirect_stderr(self.output):
            try:
                return trim.main([str(self.port), *arguments], now=now)
            except SystemExit as stop:
                return int(stop.code)

    def test_without_apply_it_only_reports(self) -> None:
        content = HEADER + history_row(days_ago(100)) + history_row(days_ago(5))
        self.history.write_bytes(content)

        self.assertEqual(self.run_trim(), 0)

        self.assertEqual(self.history.read_bytes(), content)
        self.assertIn("would remove 1 of 3 lines", self.output.getvalue())

    def test_apply_removes_old_rows_and_keeps_the_header(self) -> None:
        self.history.write_bytes(HEADER + history_row(days_ago(91)) + history_row(days_ago(89)))

        self.assertEqual(self.run_trim("--apply"), 0)

        self.assertEqual(self.history.read_bytes(), HEADER + history_row(days_ago(89)))

    def test_apply_removes_old_log_lines_across_a_new_year(self) -> None:
        now = datetime.datetime(2027, 1, 20, 10, 30)
        old = log_line(datetime.datetime(2026, 10, 1, 3, 0))
        kept = log_line(datetime.datetime(2026, 12, 5, 3, 0)) + log_line(datetime.datetime(2027, 1, 19, 3, 0))
        self.log.write_bytes(old + kept)

        self.assertEqual(self.run_trim("--apply", now=now), 0)

        self.assertEqual(self.log.read_bytes(), kept)

    def test_a_line_more_than_a_year_old_is_not_taken_for_this_year(self) -> None:
        self.log.write_bytes(log_line(datetime.datetime(2025, 12, 15, 3, 0)) + log_line(days_ago(1)))

        self.assertEqual(self.run_trim("--apply"), 0)

        self.assertEqual(self.log.read_bytes(), log_line(days_ago(1)))

    def test_a_hang_line_without_a_date_goes_with_the_next_dated_line(self) -> None:
        hang = b"05:45:55 :: PERF: game is stuck, 5 seconds so far: in step: commands\n"
        kept = hang + log_line(days_ago(10), "copied at restart")
        self.log.write_bytes(hang + log_line(days_ago(100), "copied at restart") + kept + hang)

        self.assertEqual(self.run_trim("--apply"), 0)

        self.assertEqual(self.log.read_bytes(), kept + hang)

    def test_lines_whose_date_cannot_be_read_are_kept(self) -> None:
        rows = HEADER + b"garbage \xff\n2026-99-99 10:00\tx\n" + history_row(days_ago(1))
        lines = b"Mon Dec 31 99:00:00 :: PERF: x\n"
        self.history.write_bytes(rows)
        self.log.write_bytes(lines)

        self.assertEqual(self.run_trim("--apply"), 0)

        self.assertEqual(self.history.read_bytes(), rows)
        self.assertEqual(self.log.read_bytes(), lines)

    def test_days_sets_what_is_kept_and_under_31_is_refused(self) -> None:
        content = HEADER + history_row(days_ago(40)) + history_row(days_ago(20))
        self.history.write_bytes(content)

        self.assertEqual(self.run_trim("--apply", "--days", "30"), 2)
        self.assertEqual(self.history.read_bytes(), content)

        self.assertEqual(self.run_trim("--apply", "--days", "31"), 0)
        self.assertEqual(self.history.read_bytes(), HEADER + history_row(days_ago(20)))

    def test_apply_is_refused_near_the_top_of_the_hour(self) -> None:
        content = HEADER + history_row(days_ago(100))
        self.history.write_bytes(content)

        for minute in (0, 1, 58, 59):
            self.assertEqual(self.run_trim("--apply", now=NOW.replace(minute=minute)), 1)
            self.assertEqual(self.history.read_bytes(), content)
        self.assertEqual(self.run_trim(now=NOW.replace(minute=0)), 0)

    def test_the_mode_survives_and_nothing_else_is_touched(self) -> None:
        self.history.write_bytes(HEADER + history_row(days_ago(100)))
        self.history.chmod(0o664)
        other = self.port / "log" / "errors"
        other.write_bytes(log_line(days_ago(900)))

        self.assertEqual(self.run_trim("--apply"), 0)

        self.assertEqual(stat.S_IMODE(self.history.stat().st_mode), 0o664)
        self.assertEqual(other.read_bytes(), log_line(days_ago(900)))
        self.assertEqual(os.listdir(self.port / "lib"), ["perf_history"])

    def test_a_line_added_meanwhile_is_never_lost(self) -> None:
        content = HEADER + history_row(days_ago(100))
        self.history.write_bytes(content)
        real_fsync = os.fsync

        def add_a_row(descriptor: int) -> None:
            real_fsync(descriptor)
            with open(self.history, "ab") as history:
                history.write(history_row(NOW))

        with mock.patch.object(trim.os, "fsync", add_a_row):
            self.assertEqual(self.run_trim("--apply"), 1)

        self.assertEqual(self.history.read_bytes(), content + history_row(NOW))
        self.assertEqual(os.listdir(self.port / "lib"), ["perf_history"])

    def test_a_failed_write_leaves_the_old_file_and_the_other_is_still_trimmed(self) -> None:
        content = HEADER + history_row(days_ago(100))
        self.history.write_bytes(content)
        self.log.write_bytes(log_line(days_ago(100)) + log_line(days_ago(1)))
        real_chown = os.chown
        calls = []

        def refuse_once(*arguments: object) -> None:
            calls.append(arguments)
            if len(calls) == 1:
                raise PermissionError("not the owner")
            real_chown(*arguments)

        with mock.patch.object(trim.os, "chown", refuse_once):
            self.assertEqual(self.run_trim("--apply"), 1)

        self.assertEqual(self.history.read_bytes(), content)
        self.assertEqual(os.listdir(self.port / "lib"), ["perf_history"])
        self.assertEqual(self.log.read_bytes(), log_line(days_ago(1)))

    def test_a_link_is_refused(self) -> None:
        target = self.port / "elsewhere"
        target.write_bytes(HEADER + history_row(days_ago(100)))
        self.history.symlink_to(target)

        self.assertEqual(self.run_trim("--apply"), 1)

        self.assertTrue(self.history.is_symlink())
        self.assertEqual(target.read_bytes(), HEADER + history_row(days_ago(100)))

    def test_a_missing_file_is_fine_but_a_wrong_folder_is_not(self) -> None:
        self.log.write_bytes(log_line(days_ago(1)))
        self.assertEqual(self.run_trim("--apply"), 0)
        self.assertFalse(self.history.exists())

        self.log.unlink()
        self.assertEqual(self.run_trim("--apply"), 1)
        self.assertIn("no timer files", self.output.getvalue())


if __name__ == "__main__":
    unittest.main()
