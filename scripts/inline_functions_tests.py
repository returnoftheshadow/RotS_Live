"""Exercise the inline-function check on small programs compiled with the real compiler."""

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from collections.abc import Collection
from pathlib import Path
from unittest import mock

import elf_objects
import inline_functions as inline


@unittest.skipUnless(sys.platform == "linux", "needs a compiler that writes 32-bit ELF objects")
class InlineFunctionsTest(unittest.TestCase):
    """Test the check on a throwaway project of a few source files."""

    def setUp(self) -> None:
        """Create an empty source tree and build tree."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        # Repository root of the throwaway project.
        self.root = Path(temporary.name).resolve()
        # Its build tree.
        self.build = self.root / "build"
        self.build.mkdir()
        (self.root / "src/tests").mkdir(parents=True)
        # Its compile database.
        self.entries = []

    def write(self, name: str, content: str) -> Path:
        """Write a source file named from the src folder and return its path."""
        path = self.root / "src" / name
        path.write_text(content, encoding="utf-8")
        return path

    def compile(self, name: str, content: str, *flags: str) -> Path:
        """Compile content as the source file name, record it, and return its object."""
        source = self.write(name, content)
        output = self.build / f"{len(self.entries)}.o"
        command = ["g++", "-std=c++17", "-m32", "-g", *flags, "-o", str(output), "-c", str(source)]
        subprocess.run(command, check=True, capture_output=True, text=True, timeout=60)
        self.entries.append({"directory": str(self.build), "file": str(source),
                             "command": " ".join(command)})
        return output

    def run_check(self, known: Collection[str] = ()) -> tuple[str, str]:
        """Run the command on the build and return its output and its failure message."""
        database = json.dumps(self.entries)
        (self.build / "compile_commands.json").write_text(database, encoding="utf-8")
        output = io.StringIO()
        failure = ""
        script = str(self.root / "scripts/inline_functions.py")
        with (mock.patch.object(inline, "__file__", script),
              mock.patch.object(inline, "KNOWN_DIFFERENCES", frozenset(known)),
              mock.patch("sys.argv", ["inline_functions.py", str(self.build)]),
              contextlib.redirect_stdout(output)):
            try:
                inline.main()
            except (SystemExit, ValueError) as error:
                failure = str(error)

        return output.getvalue(), failure

    def compile_two_bodies(self) -> None:
        """Compile two files that define twice(int) differently, in code of the same size."""
        self.compile("first.cpp", "inline int twice(int n) { return n + 2; }\n"
                                  "int first() { return twice(1); }\n")
        self.compile("second.cpp", "\ninline int twice(int n) { return n + 3; }\n"
                                   "int second() { return twice(1); }\n")

    def test_two_bodies_fail_with_both_places(self) -> None:
        self.compile_two_bodies()
        output, failure = self.run_check()
        self.assertNotEqual("", failure)
        self.assertIn("twice(int) has different bodies", output)
        self.assertIn("src/first.cpp:1", output)
        self.assertIn("src/second.cpp:2", output)

    def test_a_known_difference_passes_only_while_it_exists(self) -> None:
        self.compile_two_bodies()
        self.assertEqual("", self.run_check(["_Z5twicei"])[1])
        self.entries.pop()
        output, failure = self.run_check(["_Z5twicei"])
        self.assertNotEqual("", failure)
        self.assertIn("twice(int) no longer differs", output)

    def test_one_header_passes_although_addresses_and_access_differ(self) -> None:
        # Only owner.cpp defines the variable and the virtual table, so it reaches them directly.
        self.write("shared.h", "#include <string>\n#include <vector>\n"
                               "extern int total;\n"
                               "struct Base { virtual ~Base() = default; virtual void run(); };\n"
                               "struct Box : Base { std::vector<std::string> names; };\n"
                               "inline int add(int n) { total += n; return total; }\n"
                               'inline const char* label() { return "label"; }\n')
        owner = self.compile("owner.cpp", '#include "shared.h"\nint total;\nvoid Base::run() { }\n'
                                          'const char* other() { return "other"; }\n'
                                          "int owner() { Box box; label(); return add(1); }\n")
        user = self.compile("user.cpp", '#include "shared.h"\nint user() { Box box; label(); '
                                        "box.names.push_back(label()); return add(2); }\n")
        name = "_Z3addi"
        self.assertNotEqual(elf_objects.read_functions(owner)[name].code,
                            elf_objects.read_functions(user)[name].code,
                            "the compiler no longer varies the access, so this test proves nothing")
        self.assertEqual("", self.run_check()[1])

    def test_one_header_compiled_two_ways_fails(self) -> None:
        self.write("shared.h", "int fast(); int slow();\ninline int pick()\n{\n#ifdef FAST\n"
                               "    return fast();\n#else\n    return slow();\n#endif\n}\n")
        self.compile("first.cpp", '#include "shared.h"\nint first() { return pick(); }\n', "-DFAST")
        self.compile("second.cpp", '#include "shared.h"\nint second() { return pick(); }\n')
        self.assertIn("pick() has different bodies", self.run_check()[0])

    def test_two_classes_with_one_name_fail(self) -> None:
        self.compile("first.cpp", "#include <string>\nstruct Entry { std::string name; };\n"
                                  "void first() { Entry entry; }\n")
        self.compile("second.cpp", "#include <vector>\nstruct Entry { std::vector<int> ids; };\n"
                                   "void second() { Entry entry; }\n")
        self.assertIn("Entry::~Entry() has different bodies", self.run_check()[0])

    def test_an_ordinary_function_conflicts_with_an_inline_one(self) -> None:
        self.compile("first.cpp", "int before() { return 1; }\n"
                                  "int twice(int n) { return n + before(); }\n")
        self.compile("second.cpp", "inline int twice(int n) { return n + 3; }\n"
                                   "int second() { return twice(1); }\n")
        output, failure = self.run_check()
        self.assertNotEqual("", failure)
        self.assertIn("twice(int) has different bodies", output)
        self.assertIn("src/first.cpp:2", output)
        self.assertIn("src/second.cpp:1", output)

    def test_ordinary_functions_with_one_name_pass(self) -> None:
        # Each program has its own main(). Within a program the linker rejects a repeated name.
        self.compile("first.cpp", "int main() { return 1; }\n")
        self.compile("second.cpp", "int main() { return 2; }\n")
        self.assertEqual("", self.run_check()[1])

    def test_an_explicit_instantiation_passes(self) -> None:
        self.write("shared.h", "extern int total;\n"
                               "template <class T> T add(T n) { total += n; return total; }\n")
        self.compile("first.cpp", '#include "shared.h"\nint total;\ntemplate int add<int>(int);\n')
        self.compile("second.cpp", '#include "shared.h"\nint second() { return add(1); }\n')
        self.compile("third.cpp", '#include "shared.h"\nextern template int add<int>(int);\n'
                                  "int third() { return add(1); }\n")
        output, failure = self.run_check()
        self.assertEqual("", failure)
        self.assertIn("share 1 inline functions", output)

    def test_an_undeclared_specialization_fails(self) -> None:
        self.write("shared.h", "template <class T> T add(T n) { return n + 1; }\n")
        self.compile("first.cpp", '#include "shared.h"\n'
                                  "template <> int add<int>(int n) { return n + 2; }\n")
        self.compile("second.cpp", '#include "shared.h"\nint second() { return add(1); }\n')
        self.assertIn("int add<int>(int) has different bodies", self.run_check()[0])

    def test_names_each_object_when_file_names_repeat(self) -> None:
        self.write("shared.h", "int fast(); int slow();\ninline int pick()\n{\n#ifdef FAST\n"
                               "    return fast();\n#else\n    return slow();\n#endif\n}\n")
        for number, flags in enumerate((["-DFAST"], [])):
            output = self.compile("unit.cpp", '#include "shared.h"\nint use() { return pick(); }\n',
                                  *flags)
            folder = self.build / f"program{number}"
            folder.mkdir()
            moved = output.rename(folder / "unit.o")
            entry = self.entries[-1]
            entry["command"] = entry["command"].replace(str(output), str(moved))

        output, _ = self.run_check()
        self.assertIn("program0/unit.o", output)
        self.assertIn("program1/unit.o", output)

    def test_private_helpers_and_test_code_pass(self) -> None:
        self.compile("first.cpp", "namespace { inline int twice(int n) { return n + 2; } }\n"
                                  "int first() { return twice(1); }\n")
        self.compile("second.cpp", "static inline int twice(int n) { return n + 3; }\n"
                                   "inline int shared(int n) { return n; }\n"
                                   "int second() { return twice(1) + shared(1); }\n")
        self.compile("tests/helper.cpp", "inline int shared(int n) { return n + 4; }\n"
                                         "int helper() { return shared(1); }\n")
        self.compile("third.cpp", "inline int shared(int n) { return n + 5; }\n"
                                  "int third() { return shared(1); }\n", "-DTESTING")
        self.assertEqual("", self.run_check()[1])

    def test_rejects_an_unusable_build(self) -> None:
        self.assertIn("No production objects", self.run_check()[1])
        self.compile("optimized.cpp", "int optimized() { return 1; }\n", "-O2")
        self.compile("plain.cpp", "int plain() { return 1; }\n")
        self.assertIn("ROTS_LIBRARY_OPTIMIZATION=-O0", self.run_check()[1])
        self.entries.clear()
        self.compile_two_bodies()
        first = self.build / "0.o"
        subprocess.run(["strip", "--strip-debug", first], check=True)
        self.assertIn("No debug information", self.run_check()[1])
        first.write_bytes(b"\x7fELF\x02\x01")
        self.assertIn("Not a 32-bit x86 object file", self.run_check()[1])
        first.unlink()
        self.assertIn("Not built", self.run_check()[1])


if __name__ == "__main__":
    unittest.main()
