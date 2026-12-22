"""Tests for the declaration checks: which new declarations need a comment, and which comments say too little."""

from __future__ import annotations

import importlib
import sys
import unittest
from typing import List, Optional, Set
from unittest import mock

from scripts.lint import declaration_checks
from scripts.lint.findings import Finding, Severity, guide_section

# The header path the header-only rules lint.
HEADER_PATH = "src/example.h"

# A source path, where only the class and member rules apply.
SOURCE_PATH = "src/example.cpp"

# The style-reference section every declaration rule cites.
COMMENTS_SECTION = 11


def lint(
    source: str,
    path: str = HEADER_PATH,
    changed: Optional[Set[int]] = None,
    paired_header: Optional[str] = None,
) -> List[Finding]:
    """The findings for source as the file at path; every line counts as changed unless changed is given."""
    if changed is None:
        changed = set(range(1, source.count("\n") + 2))
    header_source = None if paired_header is None else paired_header.encode()
    return declaration_checks.declaration_findings(path, source.encode(), changed, header_source)


def rules_of(findings: List[Finding]) -> List[str]:
    """The rule ids of findings, in order."""
    return [finding.rule for finding in findings]


@unittest.skipUnless(declaration_checks.TREE_SITTER_AVAILABLE, declaration_checks.SETUP_HINT)
class DeclarationCheckTest(unittest.TestCase):
    def assert_single(self, findings: List[Finding], rule: str, line: int, severity: Severity) -> None:
        """Asserts findings is one finding of rule at line with the given severity, citing the comments section."""
        self.assertEqual(len(findings), 1, findings)
        self.assertEqual(findings[0].rule, rule)
        self.assertEqual(findings[0].line, line)
        self.assertEqual(findings[0].severity, severity)
        self.assertEqual(findings[0].guide_section, guide_section(COMMENTS_SECTION))

    def test_an_uncommented_struct_is_flagged(self) -> None:
        findings = lint("struct room_data\n{\n    // The zone file number.\n    int vnum;\n};\n")

        self.assert_single(findings, "class-comment", 1, Severity.BLOCKING)
        self.assertIn("room_data", findings[0].message)

    def test_a_member_without_a_role_comment_is_flagged(self) -> None:
        findings = lint("// A place players can stand in.\nstruct room_data\n{\n    int vnum;\n};\n")

        self.assert_single(findings, "member-comment", 4, Severity.BLOCKING)
        self.assertIn("vnum", findings[0].message)

    def test_a_trailing_comment_covers_a_member(self) -> None:
        self.assertEqual(lint("// A place players can stand in.\nstruct room_data\n{\n    int vnum; // The zone file's number.\n};\n"), [])

    def test_one_comment_covers_a_tight_member_group(self) -> None:
        source = "// A position on the map grid.\nstruct point_data\n{\n    // Grid coordinates.\n    int x_pos;\n    int y_pos;\n};\n"

        self.assertEqual(lint(source), [])

    def test_a_blank_line_ends_a_member_group(self) -> None:
        source = "// A position on the map grid.\nstruct point_data\n{\n    // Grid coordinates.\n    int x_pos;\n\n    int y_pos;\n};\n"

        self.assert_single(lint(source), "member-comment", 7, Severity.BLOCKING)

    def test_an_uncommented_header_function_is_flagged(self) -> None:
        source = "#ifndef EXAMPLE_H\n#define EXAMPLE_H\nnamespace demo\n{\nint total_weight(int count);\n}\n#endif\n"

        findings = lint(source)

        self.assert_single(findings, "header-function-comment", 5, Severity.BLOCKING)
        self.assertIn("total_weight", findings[0].message)

    def test_an_uncommented_method_in_a_header_is_flagged(self) -> None:
        source = "// A place players can stand in.\nclass room_data\n{\npublic:\n    int light_level() const;\n};\n"

        self.assert_single(lint(source), "header-function-comment", 5, Severity.BLOCKING)

    def test_a_cpp_only_helper_is_not_flagged(self) -> None:
        self.assertEqual(lint("static int total_weight(int count)\n{\n    return count;\n}\n", path=SOURCE_PATH), [])

    def test_defaulted_and_override_functions_are_not_flagged(self) -> None:
        source = (
            "// A place players can stand in.\nclass room_data : public base_data\n{\npublic:\n"
            "    room_data() = default;\n    room_data(const room_data&) = delete;\n    void update() override;\n};\n"
        )

        self.assertEqual(lint(source), [])

    def test_an_uncommented_enumerator_is_flagged(self) -> None:
        source = "// How brightly a room is lit.\nenum class light_level\n{\n    // Pitch black.\n    DARK,\n    LIT,\n};\n"

        findings = lint(source)

        self.assert_single(findings, "enumerator-comment", 6, Severity.BLOCKING)
        self.assertIn("LIT", findings[0].message)

    def test_an_uncommented_enum_is_flagged(self) -> None:
        findings = lint("enum class light_level\n{\n    DARK, // Pitch black.\n};\n")

        self.assert_single(findings, "enum-comment", 1, Severity.BLOCKING)

    def test_an_acmd_definition_is_not_flagged(self) -> None:
        self.assertEqual(lint("ACMD(do_look)\n{\n    return;\n}\nSPECIAL(guild)\n{\n}\n"), [])

    def test_a_parse_error_region_gives_no_blocking_finding(self) -> None:
        source = "int broken( { ;\nstruct after_error { int kept; };\nint also_broken(;\n"

        findings = lint(source)

        self.assertEqual([finding for finding in findings if finding.severity is Severity.BLOCKING], [])

    def test_a_parse_error_inside_a_class_skips_only_the_broken_member(self) -> None:
        source = "// Holds rooms.\nstruct room_data\n{\n    int broken[;\n    int vnum;\n};\n"

        self.assert_single(lint(source), "member-comment", 5, Severity.BLOCKING)

    def test_a_macro_declaration_in_a_header_is_not_flagged(self) -> None:
        self.assertEqual(lint("ACMD(do_look);\nSPECIAL(guild);\n"), [])

    def test_a_method_returning_a_reference_is_a_header_function(self) -> None:
        source = "// Holds rooms.\nclass room_data\n{\npublic:\n    room_data& chain(int count);\n};\n"

        findings = lint(source)

        self.assert_single(findings, "header-function-comment", 5, Severity.BLOCKING)
        self.assertIn("chain", findings[0].message)

    def test_a_method_returning_an_rvalue_reference_is_a_header_function(self) -> None:
        source = "// Holds rooms.\nclass room_data\n{\npublic:\n    std::string&& take();\n};\n"

        self.assert_single(lint(source), "header-function-comment", 5, Severity.BLOCKING)

    def test_a_reference_returning_assignment_operator_is_a_header_function(self) -> None:
        source = "// Holds rooms.\nclass room_data\n{\npublic:\n    room_data& operator=(const room_data& other);\n};\n"

        self.assert_single(lint(source), "header-function-comment", 5, Severity.BLOCKING)

    def test_a_reference_returning_override_is_not_flagged(self) -> None:
        source = (
            "// Holds rooms.\nclass room_data : public base_data\n{\npublic:\n"
            "    base_data& get() override;\n    const base_data& peek() const override;\n};\n"
        )

        self.assertEqual(lint(source), [])

    def test_a_final_method_is_not_flagged(self) -> None:
        source = "// Holds rooms.\nclass room_data : public base_data\n{\npublic:\n    void update() final;\n};\n"

        self.assertEqual(lint(source), [])

    def test_a_reference_returning_method_ends_a_member_group(self) -> None:
        source = (
            "// Holds rooms.\nclass room_data\n{\n    // Grid coordinates.\n    int x_pos;\n"
            "    room_data& chain(int count);\n};\n"
        )

        self.assert_single(lint(source), "header-function-comment", 6, Severity.BLOCKING)

    def test_a_free_function_returning_a_reference_is_flagged(self) -> None:
        findings = lint("std::string& free_ref(int count);\nstd::string&& take_ref(int count);\n")

        self.assertEqual(rules_of(findings), ["header-function-comment", "header-function-comment"])
        self.assertIn("free_ref", findings[0].message)
        self.assertIn("take_ref", findings[1].message)

    def test_unchanged_declarations_are_not_reported(self) -> None:
        source = "struct room_data\n{\n    int vnum;\n    // The zone that resets it.\n    int zone;\n};\n"

        self.assertEqual(lint(source, changed={4, 5}), [])

    def test_a_changed_member_in_an_unchanged_struct_is_reported(self) -> None:
        source = "struct room_data\n{\n    int vnum;\n    int zone;\n};\n"

        self.assert_single(lint(source, changed={4}), "member-comment", 4, Severity.BLOCKING)

    def test_a_function_pointer_member_is_a_data_member(self) -> None:
        source = "// Hooks.\nstruct hook_data\n{\n    void (*callback)(int);\n};\n"

        self.assert_single(lint(source), "member-comment", 4, Severity.BLOCKING)

    def test_name_echo_is_advisory(self) -> None:
        findings = lint("// A place players can stand in.\nstruct room_data\n{\n    // Character set.\n    int charset;\n};\n")

        self.assert_single(findings, "name-echo", 5, Severity.ADVISORY)

    def test_a_comment_that_adds_meaning_is_not_an_echo(self) -> None:
        source = "// A place players can stand in.\nstruct room_data\n{\n    // Character set the client negotiated.\n    int charset;\n};\n"

        self.assertEqual(lint(source), [])

    def test_a_contract_only_on_the_definition_is_advisory(self) -> None:
        header = "// A place players can stand in.\nclass room_data\n{\npublic:\n    void reset(int zone);\n};\n"
        source = "// Restores the room's zone-file state; never fails.\nvoid room_data::reset(int zone)\n{\n}\n"

        findings = lint(source, path=SOURCE_PATH, paired_header=header)

        self.assert_single(findings, "contract-on-definition", 2, Severity.ADVISORY)
        self.assertIn("reset", findings[0].message)

    def test_a_contract_on_both_is_not_flagged(self) -> None:
        header = "// A place players can stand in.\nclass room_data\n{\npublic:\n    // Restores the room.\n    void reset(int zone);\n};\n"
        source = "// Restores the room's zone-file state.\nvoid room_data::reset(int zone)\n{\n}\n"

        self.assertEqual(lint(source, path=SOURCE_PATH, paired_header=header), [])

    def test_no_paired_header_gives_no_contract_finding(self) -> None:
        source = "// Restores the room's zone-file state.\nvoid room_data::reset(int zone)\n{\n}\n"

        self.assertEqual(lint(source, path=SOURCE_PATH), [])

    def test_crlf_line_endings_give_the_same_lines(self) -> None:
        source = "// A place players can stand in.\r\nstruct room_data\r\n{\r\n    // The zone file number.\r\n    int vnum;\r\n\r\n    int zone;\r\n};\r\n"

        self.assert_single(lint(source), "member-comment", 7, Severity.BLOCKING)

    def test_nothing_changed_gives_no_findings(self) -> None:
        self.assertEqual(lint("struct room_data\n{\n    int vnum;\n};\n", changed=set()), [])


class MissingTreeSitterTest(unittest.TestCase):
    def tearDown(self) -> None:
        importlib.reload(declaration_checks)

    def test_missing_tree_sitter_gives_one_advisory(self) -> None:
        with mock.patch.dict(sys.modules, {"tree_sitter": None}):
            importlib.reload(declaration_checks)

            findings = declaration_checks.declaration_findings(HEADER_PATH, b"struct room_data { int vnum; };\n", {1}, None)

        self.assertFalse(declaration_checks.TREE_SITTER_AVAILABLE)
        self.assertEqual(len(findings), 1, findings)
        self.assertEqual(findings[0].rule, "tree-sitter-missing")
        self.assertEqual(findings[0].severity, Severity.ADVISORY)
        self.assertEqual(findings[0].guide_section, guide_section(COMMENTS_SECTION))
        self.assertIn(declaration_checks.SETUP_HINT, findings[0].message)


if __name__ == "__main__":
    unittest.main()
