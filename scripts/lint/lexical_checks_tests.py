"""Tests for the lexical checks: each rule fires on a changed line and stays quiet on its look-alikes."""

from __future__ import annotations

import unittest
from typing import List, Optional, Set

from scripts.lint.findings import Finding, Severity, guide_section
from scripts.lint.lexical_checks import POSIX_EXEMPT_FILES, is_posix_exempt, lexical_findings

# The path most tests lint: an ordinary source file outside the POSIX exemptions.
SOURCE_PATH = "src/example.cpp"

# A header path, for the header-only rules.
HEADER_PATH = "src/example.h"


def lint(source: str, path: str = SOURCE_PATH, changed: Optional[Set[int]] = None) -> List[Finding]:
    """The findings for source as the file at path; every line counts as changed unless changed is given."""
    lines = source.splitlines()
    if changed is None:
        changed = set(range(1, len(lines) + 1))
    return lexical_findings(path, lines, changed)


def rules_of(findings: List[Finding]) -> List[str]:
    """The rule ids of findings, in order."""
    return [finding.rule for finding in findings]


class LexicalCheckTestCase(unittest.TestCase):
    def assert_single(self, findings: List[Finding], rule: str, line: int, severity: Severity, section: int) -> None:
        """Asserts findings is one finding of rule at line with the given severity and guide section."""
        self.assertEqual(len(findings), 1, findings)
        self.assertEqual(findings[0].rule, rule)
        self.assertEqual(findings[0].line, line)
        self.assertEqual(findings[0].severity, severity)
        self.assertEqual(findings[0].guide_section, guide_section(section))

    def assert_rule_absent(self, findings: List[Finding], rule: str) -> None:
        """Asserts no finding in findings has rule."""
        self.assertNotIn(rule, rules_of(findings), findings)


class ShortNameTest(LexicalCheckTestCase):
    def test_short_name_flags_ch_parameter(self) -> None:
        findings = lint("void greet(char_data* ch);")

        self.assert_single(findings, "short-name", 1, Severity.BLOCKING, 2)
        self.assertIn("ch", findings[0].message)

    def test_short_name_flags_legacy_pointer_spacing(self) -> None:
        self.assertEqual(rules_of(lint("void greet(char_data *ch, int cmd);")), ["short-name"])

    def test_short_name_flags_template_typed_local(self) -> None:
        self.assertEqual(rules_of(lint("std::vector<int> xs;")), ["short-name"])

    def test_loop_counter_i_is_flagged(self) -> None:
        findings = lint("for (int i = 0; i < count; ++i)")

        self.assert_single(findings, "short-name", 1, Severity.BLOCKING, 2)

    def test_lambda_parameter_e_is_flagged(self) -> None:
        findings = lint("auto handler = [](const event_data& e) -> void { use(e); };")

        self.assert_single(findings, "short-name", 1, Severity.BLOCKING, 2)

    def test_a_three_letter_name_is_allowed(self) -> None:
        self.assertEqual(lint("int hit = 0;"), [])

    def test_short_name_ignores_return_value(self) -> None:
        self.assertEqual(lint("return x;"), [])

    def test_short_name_ignores_labels_and_case_values(self) -> None:
        self.assertEqual(lint("case UP:\nretry:\ngoto ok;\ncase 'x':"), [])

    def test_short_name_ignores_operator_declarations(self) -> None:
        self.assertEqual(lint("bool operator==(const room_data& other) const;\nexplicit operator bool() const;"), [])

    def test_short_name_ignores_template_arguments(self) -> None:
        self.assertEqual(lint("std::pair<int, int> positions;\nstd::map<int, std::vector<int>> rooms;"), [])

    def test_short_name_ignores_template_type_parameters(self) -> None:
        self.assertEqual(lint("template <typename T, class U>"), [])

    def test_short_name_ignores_binary_operators(self) -> None:
        self.assertEqual(lint("if (ready && ok)\nvalue = width * dx;\nmask = flags & ab;"), [])

    def test_short_name_ignores_comparison_chains(self) -> None:
        self.assertEqual(lint("if (low < value && high > hi)"), [])

    def test_short_name_ignores_two_letter_namespace_qualifier(self) -> None:
        self.assertEqual(lint("const fs::path file_path(name);\nconst fs::file_status status = fs::status(file_path);"), [])

    def test_short_name_ignores_macro_parameters(self) -> None:
        self.assertEqual(lint("#define GET_NAME(ch) ((ch)->player.name)"), [])


class BannedCallTest(LexicalCheckTestCase):
    def test_banned_call_flags_sprintf(self) -> None:
        findings = lint('int count = 0;\nchar buffer[8];\nsprintf(buf, "x");', changed={3})

        self.assert_single(findings, "banned-call", 3, Severity.BLOCKING, 3)

    def test_banned_call_flags_atoi_in_the_parsing_section(self) -> None:
        findings = lint("int level = atoi(argument);")

        self.assert_single(findings, "banned-call", 1, Severity.BLOCKING, 7)

    def test_banned_call_flags_each_call_on_a_line(self) -> None:
        self.assertEqual(rules_of(lint("free(buffer); buffer = malloc(size);")), ["banned-call", "banned-call"])

    def test_banned_call_ignores_sprintf_in_a_string(self) -> None:
        self.assertEqual(lint('send_to_char(character, "use sprintf(buf) here");'), [])

    def test_banned_call_ignores_sprintf_in_a_comment(self) -> None:
        self.assertEqual(lint("int value = 1; // sprintf(buf) was the old way"), [])

    def test_banned_call_ignores_sprintf_in_a_block_comment(self) -> None:
        self.assertEqual(lint("/* first line\n   sprintf(buf, x);\n*/"), [])

    def test_banned_call_ignores_sprintf_in_a_raw_string(self) -> None:
        self.assertEqual(lint('auto text = R"doc(first\nsprintf(buf);\n)doc";'), [])

    def test_banned_call_ignores_snprintf(self) -> None:
        self.assertEqual(lint('snprintf(buffer, sizeof(buffer), "x");'), [])

    def test_banned_call_ignores_member_free(self) -> None:
        self.assertEqual(lint("pool.free(slot);\nallocator->malloc(size);"), [])


class NullMacroTest(LexicalCheckTestCase):
    def test_null_macro_flags_comparison(self) -> None:
        self.assert_single(lint("if (room == NULL)"), "null-macro", 1, Severity.BLOCKING, 3)

    def test_null_macro_ignores_null_in_a_comment(self) -> None:
        self.assertEqual(lint("// returns NULL when missing"), [])

    def test_null_macro_ignores_null_in_a_string(self) -> None:
        self.assertEqual(lint('log("NULL room");'), [])


class CreateMacroTest(LexicalCheckTestCase):
    def test_create_macro_flags_create(self) -> None:
        self.assert_single(lint("CREATE(room, room_data, 1);"), "create-macro", 1, Severity.BLOCKING, 4)

    def test_create_macro_flags_recreate(self) -> None:
        self.assertEqual(rules_of(lint("RECREATE(rooms, room_data, count);")), ["create-macro"])

    def test_create_macro_ignores_longer_names(self) -> None:
        self.assertEqual(lint("CREATE_ROOM(vnum);"), [])


class CCastTest(LexicalCheckTestCase):
    def test_c_cast_flags_int_cast(self) -> None:
        self.assert_single(lint("int whole = (int) fraction;"), "c-cast", 1, Severity.BLOCKING, 3)

    def test_c_cast_flags_data_pointer_cast(self) -> None:
        self.assertEqual(rules_of(lint("auto target = (char_data *)pointer;")), ["c-cast"])

    def test_c_cast_flags_cast_after_return(self) -> None:
        self.assertEqual(rules_of(lint("return (long)count;")), ["c-cast"])

    def test_c_cast_flags_cast_of_a_character_literal(self) -> None:
        self.assertEqual(rules_of(lint("memset(buffer, (char)'\\0', size);")), ["c-cast"])

    def test_c_cast_ignores_function_declaration(self) -> None:
        self.assertEqual(lint("int get_level(int) const;\nvoid reset(char_data*) noexcept;"), [])

    def test_c_cast_ignores_sizeof(self) -> None:
        self.assertEqual(lint("auto bytes = sizeof(int) * count;"), [])

    def test_c_cast_ignores_macro_definition(self) -> None:
        self.assertEqual(lint("#define TO_INT(value) ((int) value)"), [])


class DefineConstantTest(LexicalCheckTestCase):
    def test_define_constant_flags_number(self) -> None:
        self.assert_single(lint("#define MAX_LEVEL 100"), "define-constant", 1, Severity.BLOCKING, 3)

    def test_define_constant_flags_string(self) -> None:
        self.assertEqual(rules_of(lint('#define GREETING "hello"')), ["define-constant"])

    def test_define_constant_flags_bit_flag(self) -> None:
        self.assertEqual(rules_of(lint("#define AFF_BLIND (1 << 3)")), ["define-constant"])

    def test_define_constant_ignores_include_guard(self) -> None:
        self.assertEqual(lint("#ifndef FOO_H\n#define FOO_H"), [])

    def test_define_constant_ignores_valued_include_guard(self) -> None:
        self.assertEqual(lint("#ifndef FOO_H\n#define FOO_H 1"), [])

    def test_define_constant_ignores_function_macro(self) -> None:
        self.assertEqual(lint("#define TWICE(value) 2"), [])

    def test_define_constant_ignores_symbolic_value(self) -> None:
        self.assertEqual(lint("#define SHORT_NAME long_name"), [])


class PosixHeaderTest(LexicalCheckTestCase):
    def test_posix_header_flags_unistd(self) -> None:
        self.assert_single(lint("#include <unistd.h>"), "posix-header", 1, Severity.BLOCKING, 3)

    def test_posix_header_flags_sys_header(self) -> None:
        self.assertEqual(rules_of(lint("#include <sys/socket.h>")), ["posix-header"])

    def test_posix_header_ignores_sys_socket_in_comm(self) -> None:
        self.assertEqual(lint("#include <sys/socket.h>", path="src/comm.cpp"), [])

    def test_posix_header_ignores_account_management_files(self) -> None:
        self.assertEqual(lint("#include <crypt.h>", path="src/account_management_store.cpp"), [])

    def test_posix_header_ignores_standard_headers(self) -> None:
        self.assertEqual(lint("#include <filesystem>\n#include <csignal>"), [])

    def test_posix_exempt_matches_the_listed_files(self) -> None:
        self.assertIn("src/comm.cpp", POSIX_EXEMPT_FILES)
        self.assertTrue(is_posix_exempt("src/signals.cpp"))
        self.assertTrue(is_posix_exempt("src/account_management.h"))
        self.assertFalse(is_posix_exempt("src/db.cpp"))
        self.assertFalse(is_posix_exempt("tests/src/comm.cpp"))


class KCamelConstantTest(LexicalCheckTestCase):
    def test_kcamel_constant_flags_constexpr(self) -> None:
        self.assert_single(lint("constexpr int kMaxLevel = 100;"), "kcamel-constant", 1, Severity.BLOCKING, 2)

    def test_kcamel_constant_flags_static_const(self) -> None:
        self.assertEqual(rules_of(lint("static const char* kGreeting = nullptr;")), ["kcamel-constant"])

    def test_kcamel_constant_ignores_upper_case(self) -> None:
        self.assertEqual(lint("constexpr int MAX_LEVEL = 100;"), [])

    def test_kcamel_constant_ignores_non_constant(self) -> None:
        self.assertEqual(lint("int kMaxLevel = 100;"), [])


class UsingNamespaceHeaderTest(LexicalCheckTestCase):
    def test_using_namespace_header_flags_header(self) -> None:
        findings = lint("using namespace std;", path=HEADER_PATH)

        self.assert_single(findings, "using-namespace-header", 1, Severity.BLOCKING, 8)

    def test_using_namespace_header_ignores_source_file(self) -> None:
        self.assertEqual(lint("using namespace std;"), [])


class PragmaOnceTest(LexicalCheckTestCase):
    def test_pragma_once_flags_pragma(self) -> None:
        self.assert_single(lint("#pragma once", path=HEADER_PATH), "pragma-once", 1, Severity.BLOCKING, 9)

    def test_pragma_once_ignores_other_pragmas(self) -> None:
        self.assertEqual(lint("#pragma pack(push, 1)"), [])


class TrackingHandleTest(LexicalCheckTestCase):
    def test_tracking_handle_flags_task_id(self) -> None:
        findings = lint("// Fixes TASK-9999 for the parser")

        self.assert_single(findings, "tracking-handle", 1, Severity.BLOCKING, 11)

    def test_tracking_handle_flags_pull_request_number(self) -> None:
        self.assertEqual(rules_of(lint("int value = 1; /* see PR #9999 */")), ["tracking-handle"])

    def test_tracking_handle_flags_inside_a_block_comment(self) -> None:
        self.assertEqual(rules_of(lint("/*\n * Task 9999 moved this\n */")), ["tracking-handle"])

    def test_tracking_handle_flags_plan_paths(self) -> None:
        self.assertEqual(rules_of(lint("// see docs/superpowers/plan.md\n// and backlog/tasks")), ["tracking-handle", "tracking-handle"])

    def test_tracking_handle_ignores_string_literal(self) -> None:
        self.assertEqual(lint('send_to_char(character, "TASK-9999 PR #9999");'), [])

    def test_tracking_handle_ignores_ordinary_words(self) -> None:
        self.assertEqual(lint("// the task queue holds PRIORITY items"), [])


class HistoryWordingTest(LexicalCheckTestCase):
    def test_history_wording_flags_previously(self) -> None:
        findings = lint("// Previously this skipped dead rooms")

        self.assert_single(findings, "history-wording", 1, Severity.ADVISORY, 11)

    def test_history_wording_flags_the_old_behaviour(self) -> None:
        self.assertEqual(rules_of(lint("// keeps the old behaviour for scripts")), ["history-wording"])

    def test_history_wording_flags_used_to_after_a_subject(self) -> None:
        self.assertEqual(rules_of(lint("// this used to set six members")), ["history-wording"])

    def test_history_wording_ignores_used_to_for_a_purpose(self) -> None:
        self.assertEqual(lint("// the buffer is used to store work\n// Used to get value ranges"), [])

    def test_history_wording_ignores_code(self) -> None:
        self.assertEqual(lint("bool previously_seen = false;"), [])

    def test_history_wording_ignores_present_tense(self) -> None:
        self.assertEqual(lint("// skips dead rooms"), [])


class ChangedLinesAndExemptionsTest(LexicalCheckTestCase):
    def test_unchanged_lines_are_never_reported(self) -> None:
        source = "\n".join(
            (
                "sprintf(buf, x);",
                "if (room == NULL)",
                "CREATE(room, room_data, 1);",
                "#include <unistd.h>",
                "int level = atoi(argument);",
                "constexpr int kMaxLevel = 1;",
            )
        )

        findings = lint(source, changed={5})

        self.assertEqual([(finding.rule, finding.line) for finding in findings], [("banned-call", 5)])

    def test_findings_carry_the_path(self) -> None:
        self.assertEqual([finding.path for finding in lint("#pragma once", path=HEADER_PATH)], [HEADER_PATH])

    def test_an_empty_change_reports_nothing(self) -> None:
        self.assertEqual(lint("sprintf(buf, x);", changed=set()), [])

    def test_a_signed_note_block_is_exempt(self) -> None:
        source = "\n".join(
            (
                "// Note(alice): sprintf here is deliberate",
                "// TASK-9999 tracks the replacement",
                "sprintf(buf, x);",
            )
        )

        findings = lint(source)

        self.assertEqual([(finding.rule, finding.line) for finding in findings], [("banned-call", 3)])

    def test_a_note_block_ends_at_the_first_code_line(self) -> None:
        source = "// Note(bob): keep\nint value = NULL; // TASK-9999"

        self.assertEqual(rules_of(lint(source)), ["null-macro", "tracking-handle"])


if __name__ == "__main__":
    unittest.main()
