"""Tests for the finding record, the style-reference sections and the text and Markdown reports."""

from __future__ import annotations

import unittest

from scripts.lint.findings import (
    GUIDE_SECTIONS,
    Finding,
    Severity,
    blocking,
    format_markdown,
    format_text,
    guide_section,
)


def make_finding(path: str, line: int, severity: Severity = Severity.BLOCKING, message: str = "a message") -> Finding:
    """A finding in the Readability section with the given location, severity and message."""
    return Finding(
        path=path,
        line=line,
        rule="test-rule",
        message=message,
        guide_section=guide_section(8),
        severity=severity,
    )


class GuideSectionTest(unittest.TestCase):
    def test_there_are_fourteen_sections_in_order(self) -> None:
        self.assertEqual(len(GUIDE_SECTIONS), 14)
        self.assertEqual(GUIDE_SECTIONS[0], "1. Formatting")
        self.assertEqual(GUIDE_SECTIONS[2], "3. Portable, modern C++17")
        self.assertEqual(GUIDE_SECTIONS[5], "6. Compile-time checks, attributes and const")
        self.assertEqual(GUIDE_SECTIONS[13], "14. Reviewing")
        for index, section in enumerate(GUIDE_SECTIONS, start=1):
            self.assertTrue(section.startswith(f"{index}. "), section)

    def test_guide_section_looks_up_by_number(self) -> None:
        self.assertEqual(guide_section(1), "1. Formatting")
        self.assertEqual(guide_section(8), "8. Readability")
        self.assertEqual(guide_section(11), "11. Comments")
        self.assertEqual(guide_section(14), "14. Reviewing")

    def test_guide_section_rejects_a_number_outside_one_to_fourteen(self) -> None:
        for number in (0, 15, -1):
            with self.assertRaises(ValueError):
                guide_section(number)


class FormatTextTest(unittest.TestCase):
    def test_format_text_sorts_by_path_then_line(self) -> None:
        findings = [
            make_finding("src/b.cpp", 3),
            make_finding("src/a.cpp", 20, Severity.ADVISORY),
            make_finding("src/a.cpp", 4),
        ]

        lines = format_text(findings).splitlines()

        self.assertEqual(
            lines,
            [
                "src/a.cpp:4: [blocking] test-rule: a message (style reference: 8. Readability)",
                "src/a.cpp:20: [advisory] test-rule: a message (style reference: 8. Readability)",
                "src/b.cpp:3: [blocking] test-rule: a message (style reference: 8. Readability)",
            ],
        )

    def test_format_text_of_no_findings_is_empty(self) -> None:
        self.assertEqual(format_text([]), "")


class FormatMarkdownTest(unittest.TestCase):
    def test_format_markdown_writes_a_sorted_table(self) -> None:
        findings = [make_finding("src/b.cpp", 3), make_finding("src/a.cpp", 9, Severity.ADVISORY)]

        lines = format_markdown(findings).splitlines()

        self.assertEqual(lines[0], "| File | Line | Severity | Rule | Message | Section |")
        self.assertEqual(lines[1], "| --- | --- | --- | --- | --- | --- |")
        self.assertEqual(lines[2], "| src/a.cpp | 9 | advisory | test-rule | a message | 8. Readability |")
        self.assertEqual(lines[3], "| src/b.cpp | 3 | blocking | test-rule | a message | 8. Readability |")
        self.assertEqual(len(lines), 4)

    def test_format_markdown_escapes_pipes_in_messages(self) -> None:
        table = format_markdown([make_finding("src/a.cpp", 1, message="use a || b")])

        self.assertIn("| use a \\|\\| b |", table)

    def test_format_markdown_of_no_findings_says_so(self) -> None:
        self.assertEqual(format_markdown([]).splitlines(), ["No findings."])


class BlockingTest(unittest.TestCase):
    def test_blocking_keeps_only_blocking_findings_in_order(self) -> None:
        first = make_finding("src/b.cpp", 1)
        advisory = make_finding("src/a.cpp", 2, Severity.ADVISORY)
        second = make_finding("src/a.cpp", 3)

        self.assertEqual(blocking([first, advisory, second]), [first, second])

    def test_a_finding_is_immutable(self) -> None:
        finding = make_finding("src/a.cpp", 1)

        with self.assertRaises(AttributeError):
            finding.line = 2  # type: ignore[misc]


if __name__ == "__main__":
    unittest.main()
