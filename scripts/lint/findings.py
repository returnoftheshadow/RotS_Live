"""What every check reports: one finding per rule broken on a changed line, and its text and Markdown reports.

Each finding names the style-reference section that explains its rule. Checks take that name
from guide_section, so the headings are spelled in one place.
"""

from __future__ import annotations

import enum
from dataclasses import dataclass
from typing import Tuple

# The style reference's section headings, in order; section n is GUIDE_SECTIONS[n - 1].
GUIDE_SECTIONS: Tuple[str, ...] = (
    "1. Formatting",
    "2. Naming",
    "3. Portable, modern C++17",
    "4. Ownership and lifetime",
    "5. Values, containers and algorithms",
    "6. Compile-time checks, attributes and const",
    "7. Parsing, numbers and errors",
    "8. Readability",
    "9. Responsibilities and files",
    "10. No duplication",
    "11. Comments",
    "12. Hot paths",
    "13. Tests",
    "14. Reviewing",
)

# The header and separator rows of the Markdown findings table.
MARKDOWN_TABLE_HEADER = (
    "| File | Line | Severity | Rule | Message | Section |",
    "| --- | --- | --- | --- | --- | --- |",
)

# What format_markdown writes when there is nothing to report.
NO_FINDINGS_MARKDOWN = "No findings."


class Severity(enum.Enum):
    """Whether a finding stops an agent from finishing (blocking) or is only reported (advisory)."""

    BLOCKING = "blocking"
    ADVISORY = "advisory"


@dataclass(frozen=True)
class Finding:
    """One rule broken on one changed line."""

    # The file's path relative to the repository root.
    path: str
    # The 1-based line number in the new version of the file.
    line: int
    # The rule's kebab-case id, such as "missing-braces".
    rule: str
    # What is wrong and what to do instead, for the person reading the report.
    message: str
    # The style-reference section that explains the rule, always an entry of GUIDE_SECTIONS.
    guide_section: str
    # Whether the finding blocks.
    severity: Severity


def guide_section(number: int) -> str:
    """The heading of style-reference section number; raises ValueError unless number is 1 to 14."""
    if not 1 <= number <= len(GUIDE_SECTIONS):
        raise ValueError(
            f"style reference section {number} does not exist; sections run from 1 to {len(GUIDE_SECTIONS)}"
        )
    return GUIDE_SECTIONS[number - 1]


def _sorted_by_location(findings: list[Finding]) -> list[Finding]:
    """findings ordered by path, then line; findings at the same location keep their order."""
    return sorted(findings, key=lambda finding: (finding.path, finding.line))


def format_text(findings: list[Finding]) -> str:
    """One `path:line: [severity] rule: message (style reference: section)` line per finding, sorted by location.

    An empty list gives an empty string.
    """
    return "\n".join(
        f"{finding.path}:{finding.line}: [{finding.severity.value}] {finding.rule}: {finding.message}"
        f" (style reference: {finding.guide_section})"
        for finding in _sorted_by_location(findings)
    )


def _markdown_cell(text: str) -> str:
    """text made safe for one Markdown table cell: pipes escaped and line breaks turned into spaces."""
    return text.replace("|", "\\|").replace("\r\n", " ").replace("\n", " ").replace("\r", " ")


def format_markdown(findings: list[Finding]) -> str:
    """A Markdown table of findings, sorted by location, for the CI summary; no findings gives one line saying so."""
    if not findings:
        return NO_FINDINGS_MARKDOWN
    rows = list(MARKDOWN_TABLE_HEADER)
    for finding in _sorted_by_location(findings):
        cells = (
            finding.path,
            str(finding.line),
            finding.severity.value,
            finding.rule,
            finding.message,
            finding.guide_section,
        )
        rows.append("| " + " | ".join(_markdown_cell(cell) for cell in cells) + " |")
    return "\n".join(rows)


def blocking(findings: list[Finding]) -> list[Finding]:
    """The blocking findings, in their original order."""
    return [finding for finding in findings if finding.severity is Severity.BLOCKING]
