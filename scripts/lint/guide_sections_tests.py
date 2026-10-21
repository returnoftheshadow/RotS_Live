"""Tests that docs/style-reference.md matches the linter: its section headings and the rules it says check each section."""

from __future__ import annotations

import re
import unittest
from pathlib import Path
from typing import Dict, List, Set, Tuple

from scripts.lint.declaration_checks import (
    CONTRACT_ON_DEFINITION_RULE,
    NAME_ECHO_RULE,
    REQUIRED_COMMENT_RULES,
)
from scripts.lint.findings import GUIDE_SECTIONS, Severity, guide_section
from scripts.lint.format_check import FORMATTING_SECTION
from scripts.lint.lexical_checks import LEXICAL_RULES
from scripts.lint.tidy_check import RULE_PREFIX, SECTION_BY_CHECK

# The style reference, found from this file's place in scripts/lint/.
GUIDE_PATH = Path(__file__).resolve().parents[2] / "docs" / "style-reference.md"

# A numbered section heading; group title is the heading text after "## ".
SECTION_HEADING = re.compile(r"^## (?P<title>\d+\. .+?)\s*$")

# The start of a line naming the rules that check a section's rules.
CHECKED_BY_PREFIX = "Checked by:"

# One rule on a Checked by line: the rule id in backticks, then its severity in parentheses.
CHECKED_RULE = re.compile(r"`(?P<rule>[a-z0-9:-]+)` \((?P<severity>blocking|advisory)\)")

# The format check's rule id, which format_check.py writes inline.
FORMAT_RULE = "format"

# The section every declaration rule cites.
DECLARATION_SECTION = 11


def guide_lines() -> List[str]:
    """The style reference's lines."""
    return GUIDE_PATH.read_text(encoding="utf-8").splitlines()


def known_rules() -> Dict[str, Set[Tuple[Severity, str]]]:
    """Each linter rule id to the severities and sections its findings can carry."""
    rules: Dict[str, Set[Tuple[Severity, str]]] = {}
    for lexical_rule in LEXICAL_RULES:
        rules.setdefault(lexical_rule.rule, set()).add((lexical_rule.severity, guide_section(lexical_rule.section)))
    declaration_rules = REQUIRED_COMMENT_RULES + (NAME_ECHO_RULE, CONTRACT_ON_DEFINITION_RULE)
    for declaration_rule in declaration_rules:
        rules.setdefault(declaration_rule.rule, set()).add(
            (declaration_rule.severity, guide_section(DECLARATION_SECTION))
        )
    for check, section in SECTION_BY_CHECK.items():
        rules.setdefault(RULE_PREFIX + check, set()).add((Severity.ADVISORY, guide_section(section)))
    rules.setdefault(FORMAT_RULE, set()).add((Severity.BLOCKING, guide_section(FORMATTING_SECTION)))
    return rules


def checked_rules() -> List[Tuple[str, str, str]]:
    """Every rule a Checked by line names: its section heading, rule id and stated severity, in guide order."""
    cited: List[Tuple[str, str, str]] = []
    section = ""
    for line in guide_lines():
        heading = SECTION_HEADING.match(line)
        if heading is not None:
            section = heading.group("title")
            continue
        if line.startswith(CHECKED_BY_PREFIX):
            for match in CHECKED_RULE.finditer(line):
                cited.append((section, match.group("rule"), match.group("severity")))
    return cited


class GuideSectionsTest(unittest.TestCase):
    def test_numbered_headings_are_the_guide_sections_in_order(self) -> None:
        headings = [match.group("title") for match in map(SECTION_HEADING.match, guide_lines()) if match is not None]
        self.assertEqual(tuple(headings), GUIDE_SECTIONS)

    def test_every_checked_by_rule_is_a_linter_rule_with_that_severity_and_section(self) -> None:
        rules = known_rules()
        cited = checked_rules()
        self.assertTrue(cited, "the guide names no rule on a Checked by line")
        for section, rule, severity in cited:
            with self.subTest(section=section, rule=rule):
                self.assertTrue(rule in rules, f"{rule} is not a linter rule id")
                self.assertIn((Severity(severity), section), rules[rule])

    def test_every_blocking_rule_is_named_on_a_checked_by_line(self) -> None:
        cited = {rule for _, rule, _ in checked_rules()}
        blocking_rules = {
            rule for rule, variants in known_rules().items() if any(severity is Severity.BLOCKING for severity, _ in variants)
        }
        self.assertEqual(blocking_rules - cited, set())


if __name__ == "__main__":
    unittest.main()
