"""Exercise the copied-function check on small source trees with and without copies."""

import contextlib
import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import copied_functions as copies
import cpp_functions

# A function large enough to compare.
ORIGINAL = """
int count_spaces(const char* text)
{
    int total = 0; // Running count.
    for (const char* cursor = text; *cursor; ++cursor) {
        if (*cursor == ' ')
            ++total;
    }
    return total;
}
"""

# The same function with different names, comments and layout.
RENAMED = """
static int blanks(char const* line) {
    int found = 0;
    for (const char* at = line; *at; ++at) { if (*at == ' ') ++found; } /* done */
    return found;
}
"""


def body_of(source: str) -> tuple[str, ...]:
    """Return the normalized body of the only function in source."""
    function, = cpp_functions.find_functions(source)
    return function.body


class FunctionFinderTest(unittest.TestCase):
    """Test which definitions are found and how their bodies are normalized."""

    def names(self, source: str) -> list[str]:
        """Return the names of the functions found in source."""
        functions = cpp_functions.find_functions(source)
        return [function.name for function in functions]

    def test_finds_each_form_of_definition(self) -> None:
        for source, name in (
            ("static inline int plain(int a) { return a; }", "plain"),
            ("struct room* World::find(int number) const { return 0; }", "World::find"),
            ("namespace a::b { class Box final : public Base { int size() { return 1; } }; }",
             "Box::size"),
            ("Box::Box(int a) : first{a}, second(a) { start(); }", "Box::Box"),
            ("Box::~Box() { stop(); }", "Box::~Box"),
            ("bool operator==(const Box& a, const Box& b) { return true; }", "operator=="),
            ("int Box::operator()(int a) { return a; }", "Box::operator()"),
            ("Box::operator bool() const { return true; }", "Box::operator bool"),
            ("template <class T, std::enable_if_t<(sizeof(T) > 4) && T::ok, int> = 0>\n"
             "[[nodiscard]] auto pick(T a) -> int { return a; }", "pick"),
            ("ACMD(do_say) { send(ch); }", "do_say"),
            ("extern \"C\" { void handler(int) { } }", "handler"),
        ):
            with self.subTest(source=source):
                self.assertEqual([name], self.names(source))

    def test_ignores_what_only_looks_like_a_function(self) -> None:
        for source in (
            "int declared(int a);",
            "enum class Kind { FIRST, SECOND };",
            "int table[] = { 1, 2 };",
            "auto callback = [](int a) { return a; };",
            "#define BODY(x) { x(); }\n",
            "/* int hidden() { return 1; } */ // int other() { }\n",
            'const char* text = R"(int quoted() { return 1; })";',
            "#if 0\nint disabled() { return 1; }\n#endif\n",
        ):
            with self.subTest(source=source):
                self.assertEqual([], self.names(source))

    def test_reads_each_preprocessor_branch(self) -> None:
        source = ("#ifdef _WIN32\nint open(int a) {\n#else\nlong open(int a, int b) {\n#endif\n"
                  "return a; }\n#ifdef X\nint first() { }\n#else\nint second() { }\n#endif\n"
                  "int last() { }\n")
        self.assertEqual({"open", "first", "second", "last"}, set(self.names(source)))

    def test_reports_unbalanced_braces(self) -> None:
        for source in ("int broken() { if (a) { return 1; }", "int fine() { } }"):
            with self.subTest(source=source), self.assertRaises(ValueError):
                self.names(source)

    def test_names_of_parameters_and_locals_do_not_matter(self) -> None:
        self.assertEqual(body_of(ORIGINAL), body_of(RENAMED))
        for first, second in (
            ("void f(int a[4], void (*b)(int)) { b(a[0]); }",
             "void g(int c[4], void (*d)(int)) { d(c[0]); }"),
            ("void f() { auto [a, b] = pair(); int c = a, *d = &b; use(c, d); }",
             "void f() { auto [e, g] = pair(); int h = e, *i = &g; use(h, i); }"),
            ("void f() { each([](const std::vector<int>& a) { use(a); }); }",
             "void f() { each([](const std::vector<int>& b) { use(b); }); }"),
            ("void f() { try { run(); } catch (const Error& a) { report(a); } }",
             "void f() { try { run(); } catch (const Error& b) { report(b); } }"),
        ):
            with self.subTest(first=first):
                self.assertEqual(body_of(first), body_of(second))

    def test_other_differences_do_matter(self) -> None:
        for first, second in (
            ("int f(int a) { return a + 1; }", "int f(int a) { return a + 2; }"),
            ("int f(int a) { return low(a); }", "int f(int a) { return high(a); }"),
            ("int f(Box a) { return a.width; }", "int f(Box a) { return a.height; }"),
            ("int f(int a, int b) { return a - b * a; }",
             "int f(int a, int b) { return a - b * b; }"),
            ("int f(Box name) { return name.name; }", "int f(Box size) { return size.size; }"),
        ):
            with self.subTest(first=first):
                self.assertNotEqual(body_of(first), body_of(second))


class CopiedFunctionsTest(unittest.TestCase):
    """Test the check on a throwaway repository."""

    def setUp(self) -> None:
        """Create a repository with one source file and an empty baseline."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        # Repository root.
        self.root = Path(temporary.name).resolve()
        # The recorded copies.
        self.baseline = self.root / copies.BASELINE
        self.write(str(copies.BASELINE), "")
        self.write("src/first.cpp", ORIGINAL)

    def write(self, name: str, content: str) -> None:
        """Write content to name, a path from the repository root."""
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")

    def run_check(self, *options: str) -> tuple[str, str]:
        """Run the command on the repository and return its output and its failure message."""
        output = io.StringIO()
        failure = ""
        script = str(self.root / "scripts/copied_functions.py")
        with (mock.patch.object(copies, "__file__", script),
              mock.patch("sys.argv", ["copied_functions.py", *options]),
              contextlib.redirect_stdout(output)):
            try:
                copies.main()
            except (SystemExit, ValueError) as error:
                failure = str(error)

        return output.getvalue(), failure

    def commit(self) -> str:
        """Commit every file and return the commit's full identifier."""
        identity = ["-c", "user.name=Test", "-c", "user.email=test@localhost",
                    "-c", "commit.gpgsign=false"]
        subprocess.run(["git", "init", "-q", self.root], check=True)
        subprocess.run(["git", "-C", self.root, "add", "-A"], check=True)
        subprocess.run(["git", "-C", self.root, *identity, "commit", "-qm", "state"], check=True)
        revision = subprocess.check_output(["git", "-C", self.root, "rev-parse", "HEAD"], text=True)
        return revision.strip()

    def test_accepts_a_tree_without_copies(self) -> None:
        self.write("src/second.cpp", ORIGINAL.replace("' '", "'x'"))
        self.assertEqual("", self.run_check()[1])

    def test_a_new_copy_fails_with_both_places_and_the_catalogue(self) -> None:
        self.write("src/tools/rotstool/second.cpp", "\n" + RENAMED)
        output, failure = self.run_check()
        self.assertIn("src/first.cpp:2: count_spaces", output)
        self.assertIn("src/tools/rotstool/second.cpp:3: blanks", output)
        self.assertIn("src/components/CATALOG.md", failure)

    def test_ignores_tests_small_bodies_and_copies_within_one_file(self) -> None:
        self.write("src/tests/helper.cpp", RENAMED)
        self.write("src/dice/tests/helper.cpp", RENAMED)
        self.write("src/second.h", "int size() const { return count; }")
        self.write("src/third.h", "int size() const { return count; }")
        self.write("src/first.cpp", ORIGINAL + RENAMED)
        self.assertEqual("", self.run_check()[1])

    def test_a_recorded_copy_passes_until_it_changes(self) -> None:
        self.write("src/second.cpp", RENAMED)
        self.assertEqual("", self.run_check("--update")[1])
        self.assertEqual("", self.run_check()[1])

        self.write("src/third.cpp", RENAMED)
        output, failure = self.run_check()
        self.assertNotEqual("", failure)
        self.assertIn("src/third.cpp:2: blanks repeats the body of src/first.cpp:2", output)

        (self.root / "src/third.cpp").unlink()
        (self.root / "src/second.cpp").unlink()
        output, failure = self.run_check()
        self.assertNotEqual("", failure)
        self.assertIn("second.cpp blanks is no longer a copy", output)

    def test_the_baseline_may_only_shrink_since_the_base_revision(self) -> None:
        self.write("src/second.cpp", RENAMED)
        self.run_check("--update")
        base = self.commit()
        self.assertEqual("", self.run_check("--base", base)[1])

        self.write("src/third.cpp", RENAMED)
        self.run_check("--update")
        self.assertIn("may only shrink", self.run_check("--base", base)[1])

        (self.root / "src/second.cpp").unlink()
        self.run_check("--update")
        self.assertEqual("", self.run_check("--base", base)[1], "a copy may move")

        (self.root / "src/third.cpp").unlink()
        self.run_check("--update")
        self.assertEqual("", self.baseline.read_text(encoding="utf-8"))
        self.assertEqual("", self.run_check("--base", base)[1])

    def test_copies_may_be_edited_alike(self) -> None:
        self.write("src/second.cpp", RENAMED)
        self.run_check("--update")
        base = self.commit()
        self.write("src/first.cpp", ORIGINAL.replace("' '", "'x'"))
        self.write("src/second.cpp", RENAMED.replace("' '", "'x'"))
        self.assertNotEqual("", self.run_check()[1])
        self.run_check("--update")
        self.assertEqual("", self.run_check("--base", base)[1])

    def test_groups_split_from_one_may_not_outnumber_it(self) -> None:
        first, second, third = (copies.Location(f"{name}.cpp", "same") for name in "abc")
        previous = {"0" * 12: {first, second, third}}
        self.assertEqual([], copies.find_growth(previous, {"1" * 12: {first, second}}))
        split = {"1" * 12: {first, second}, "2" * 12: {second, third}}
        self.assertEqual(1, len(copies.find_growth(previous, split)))

    def test_an_unchanged_group_leaves_a_larger_groups_allowance(self) -> None:
        first, second, third = (copies.Location(f"{name}.cpp", "same") for name in "abc")
        large, small = {first, second, third}, {first, second}
        previous = [("0" * 12, large), ("1" * 12, small)]
        for earlier in (previous, previous[::-1]):
            for smaller_key in ("1" * 12, "2" * 12):
                current = [("3" * 12, large), (smaller_key, small)]
                for later in (current, current[::-1]):
                    with self.subTest(earlier=earlier, later=later):
                        self.assertEqual([], copies.find_growth(dict(earlier), dict(later)))

    def test_a_base_without_a_baseline_allows_the_first_one(self) -> None:
        self.baseline.unlink()
        base = self.commit()
        self.write("src/second.cpp", RENAMED)
        self.write(str(copies.BASELINE), "")
        self.run_check("--update")
        self.assertEqual("", self.run_check("--base", base)[1])

    def test_rejects_malformed_input(self) -> None:
        self.assertIn("base commit", self.run_check("--base", "0" * 40)[1])
        self.write(str(copies.BASELINE), "not a fingerprint\n")
        self.assertIn("Malformed line", self.run_check()[1])
        self.write("src/broken.cpp", "int broken() {")
        self.assertIn("broken.cpp: Unclosed", self.run_check()[1])


if __name__ == "__main__":
    unittest.main()
