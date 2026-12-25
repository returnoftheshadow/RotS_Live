"""Exercise the component checks with deliberately broken build inputs."""

import contextlib
import io
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
import unittest
from collections.abc import Iterable, Mapping, Sequence
from pathlib import Path
from unittest import mock

import component_graph as graph
import makefile_parity as parity


def write_lines(path: Path, lines: Iterable[str]) -> None:
    """Write each line to path with a final newline."""
    content = "".join(f"{line}\n" for line in lines)
    path.write_text(content, encoding="utf-8")


class ComponentBuildTest(unittest.TestCase):
    """Test the same failure paths CI uses without compiling a server."""

    def setUp(self) -> None:
        """Create an empty source tree and build tree in a temporary folder."""
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        # Repository root of the throwaway project.
        self.root = Path(temporary.name).resolve()
        # Its CMake build tree.
        self.build = self.root / "build"
        self.build.mkdir()
        # Its src folder.
        self.source = self.root / "src"
        self.source.mkdir()

    def manifest(
        self, text: str
    ) -> tuple[dict[str, graph.Component], dict[str, str], set[str]]:
        """Write text as components.txt and return what read_manifest makes of it."""
        (self.build / "components.txt").write_text(text, encoding="utf-8")
        return graph.read_manifest(self.build)

    def configure_components(
        self, child_layer: int, parent_layer: int, *, cycle: bool = False
    ) -> subprocess.CompletedProcess[str]:
        """Configure a small project of three components and return CMake's result."""
        helpers = Path(__file__).resolve().parents[1] / "src/cmake"
        extra = ""
        if cycle:
            extra = "PUBLIC_DEPENDS caller"

        for name, layer, options in (
            ("provider", child_layer, extra),
            ("caller", parent_layer, "PUBLIC_DEPENDS provider PRIVATE_DEPENDS internal"),
            ("internal", 0, ""),
        ):
            folder = self.source / name
            (folder / "include").mkdir(parents=True)
            (folder / "include" / f"{name}.h").write_text("#pragma once\n", encoding="utf-8")
            (folder / "source.cpp").write_text(f'#include "{name}.h"\n', encoding="utf-8")
            (folder / "CMakeLists.txt").write_text(
                f'include("{helpers}/RotsLeaf.cmake")\n'
                f'rots_leaf({name} LAYER {layer} SOURCES source.cpp TESTS test.cpp {options})\n',
                encoding="utf-8")

        (self.source / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.18)\nproject(Probe LANGUAGES CXX)\n"
            f'include("{helpers}/RotsComponent.cmake")\n'
            "add_subdirectory(caller)\nrots_register_leaf(caller)\n"
            "get_property(records GLOBAL PROPERTY ROTS_COMPONENT_DECLARATIONS)\n"
            'file(WRITE "${CMAKE_BINARY_DIR}/manifest" "${records}")\n'
            "add_library(consumer OBJECT consumer.cpp)\n"
            "target_link_libraries(consumer PRIVATE RotS::caller)\n", encoding="utf-8")
        (self.source / "consumer.cpp").write_text(
            '#include "provider.h"\n#if __has_include("internal.h")\n#error Private leak\n#endif\n',
            encoding="utf-8")
        return subprocess.run(["cmake", "-S", self.source, "-B", self.build],
                              text=True, capture_output=True, timeout=60)

    def test_layer_and_visibility_reach_the_manifest_and_consumer(self) -> None:
        result = self.configure_components(1, 2)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertIn("caller|2|A|caller/source.cpp|provider,internal||provider",
                      (self.build / "manifest").read_text(encoding="utf-8"))
        subprocess.run(["cmake", "--build", self.build, "--target", "consumer"], check=True,
                       stdout=subprocess.PIPE, timeout=60)

    def test_cmake_rejects_upward_standalone_edges(self) -> None:
        result = self.configure_components(2, 1)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("Upward dependency", result.stderr)

    def test_cmake_rejects_recursive_component_imports(self) -> None:
        result = self.configure_components(1, 1, cycle=True)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("Cyclic dependency", result.stderr)

    def test_rejects_invalid_ownership_or_edges(self) -> None:
        for text in (
            "",
            "../bad|0|A|file.cpp||",
            "first|6|A|||",
            "first|1|A||||missing",
            "same|0|A|||\nsame|0|A|||",
            "first|0|A|file.cpp||\nsecond|0|A|||file.cpp",
            "first|0|A||missing|",
            "first|0|A||second|\nsecond|0|A||first|",
            "first|1|B||second|\nsecond|2|B|||",
            "first|2|A||second|\nsecond|2|B|||",
        ):
            with self.subTest(text=text), self.assertRaises(ValueError):
                self.manifest(text)

    def test_selects_only_production_objects_and_tracks_header_probes(self) -> None:
        directory = str(self.build)
        entries = [
            {"directory": directory, "file": "../src/unit.cpp", "command": "c++ -o unit.o"},
            {"directory": directory, "file": "../src/unit.cpp",
             "command": "c++ -DTESTING -o test.o"},
            {"directory": directory, "file": "header_checks/first-public.cpp",
             "command": "c++ -o probe.o"},
        ]
        database = self.build / "compile_commands.json"
        content = json.dumps(entries)
        database.write_text(content, encoding="utf-8")
        objects, _, probes = graph.read_objects(self.build, self.source, {"unit.cpp"})
        self.assertEqual(objects, {self.build / "unit.o": "unit.cpp"})
        self.assertEqual(probes, {self.build / "probe.o": "first"})
        with self.assertRaises(ValueError):
            graph.read_objects(self.build, self.source, {"absent.cpp"})

    def test_compiler_paths_are_relative_to_the_compile_directory(self) -> None:
        (self.build / "unit.o.d").write_text(
            "unit.o: ../src/unit.cpp \\\n ../src/with\\ spaces.h /usr/include/file.h\n",
            encoding="utf-8")
        self.assertEqual({"unit.cpp", "with spaces.h"},
                         graph.includes(self.build / "unit.o", self.source, self.build))

    @mock.patch.object(graph.subprocess, "check_output")
    def test_joins_symbol_references_and_only_baselines_legacy_edges(
            self, listing: mock.Mock) -> None:
        listing.return_value = "first.o: call U\nsecond.o: call T 0 1\nsecond.o: unused B 0 8\n"
        objects = {Path("first.o"): "first.cpp", Path("second.o"): "second.cpp"}
        with mock.patch.object(graph, "includes", return_value=set()):
            for tier in ("A", "B"):
                components, owners, _ = self.manifest(
                    f"first|0|{tier}|first.cpp||\nsecond|0|B|second.cpp||")
                directories = dict.fromkeys(objects, self.build)
                arguments = (self.source, components, owners, objects, directories, {})
                if tier == "A":
                    with self.assertRaisesRegex(ValueError, "Undeclared dependency"):
                        graph.observe_dependencies(*arguments)
                else:
                    self.assertEqual({"first": {"first.cpp -> second symbol call"}},
                                     graph.observe_dependencies(*arguments))

    @mock.patch.object(graph.subprocess, "check_output")
    def test_every_kind_of_global_definition_is_a_provider(self, listing: mock.Mock) -> None:
        objects = {Path("first.o"): "first.cpp", Path("second.o"): "second.cpp"}
        # GCC marks the static data of templates and inline functions "u", as GNU unique.
        for kind in ("T", "B", "D", "R", "S", "G", "C", "W", "V", "u"):
            with self.subTest(kind=kind):
                listing.return_value = f"first.o: shared U\nsecond.o: shared {kind} 0 4\n"
                self.assertEqual({("first.cpp", "second.cpp", "shared")}, graph.symbol_edges(objects))

    def test_only_public_headers_flow_through_a_dependency(self) -> None:
        components, owners, _ = self.manifest(
            "consumer|2|A|consumer.cpp|api||\napi|1|A|api.cpp|values,internal||values\n"
            "values|0|A|values.cpp|||\ninternal|0|A||||")
        output = self.build / "consumer.o"
        objects = {output: "consumer.cpp"}
        arguments = (self.source, components, owners, objects, {output: self.build}, {})
        public_header = "values/include/rots/values/values.h"
        private_headers = (
            "internal/include/rots/internal/internal.h", "values/private.h", "api/private.h")
        with mock.patch.object(graph, "symbol_edges", return_value=set()) as symbols:
            with mock.patch.object(graph, "includes", return_value={public_header}):
                self.assertFalse(graph.observe_dependencies(*arguments))
                symbols.return_value = {("consumer.cpp", "values.cpp", "implementation")}
                with self.assertRaisesRegex(ValueError, "symbol implementation"):
                    graph.observe_dependencies(*arguments)

            symbols.return_value = set()
            for header in private_headers:
                includes = mock.patch.object(graph, "includes", return_value={header})
                with self.subTest(header=header), includes:
                    with self.assertRaisesRegex(ValueError, "include " + header):
                        graph.observe_dependencies(*arguments)

    @mock.patch.object(graph, "symbol_edges", return_value=set())
    def test_header_probe_requires_public_edges_but_implementation_can_use_private_ones(
            self, _symbols: mock.Mock) -> None:
        components, owners, _ = self.manifest(
            "api|1|A|api.cpp|values,internal||values\nvalues|0|A||||\ninternal|0|A||||")
        output = self.build / "api-public.o"
        arguments = (self.source, components, owners)
        directories = {output: self.build}
        public_header = "values/include/rots/values/values.h"
        with mock.patch.object(graph, "includes", return_value={public_header}):
            self.assertFalse(
                graph.observe_dependencies(*arguments, {}, directories, {output: "api"}))

        private_header = "internal/include/rots/internal/internal.h"
        with mock.patch.object(graph, "includes", return_value={private_header}):
            self.assertFalse(
                graph.observe_dependencies(*arguments, {output: "api.cpp"}, directories, {}))
            with self.assertRaisesRegex(ValueError, "internal.h"):
                graph.observe_dependencies(*arguments, {}, directories, {output: "api"})

    def test_native_inventory_covers_each_component_once(self) -> None:
        source = Path(__file__).resolve().parents[1] / "src"
        names = (source / "components/standalone.txt").read_text(encoding="utf-8").splitlines()
        self.assertTrue(names)
        fragments = source.glob("*/component.mk")
        self.assertCountEqual(names, [fragment.parent.name for fragment in fragments])

    def test_catalogue_describes_each_component_once(self) -> None:
        names, rows = self.catalogue()
        self.assertCountEqual(names, [row[0] for row in rows],
            "give each component in standalone.txt exactly one row in CATALOG.md")
        for name, responsibility, _, _ in rows:
            with self.subTest(component=name):
                self.assertRegex(responsibility, r"^Decides [^.]+\.$",
                    "a responsibility is one sentence naming what the component decides")

    def test_catalogue_says_which_components_the_server_uses(self) -> None:
        source = Path(__file__).resolve().parents[1] / "src"
        included: dict[str, set[str]] = {}
        server_files = [*source.glob("*.cpp"), *source.glob("*.h"), *source.glob("mob_progs/*.cpp"),
            *source.glob("mob_progs/*.h")]
        for path in server_files:
            text = path.read_text(encoding="utf-8", errors="replace")
            for component, header in re.findall(r'#\s*include "rots/(\w+)/(\w+\.h)"', text):
                included.setdefault(component, set()).add(header)
        _, rows = self.catalogue()
        for name, _, _, live in rows:
            used = included.get(name, set())
            named = set(re.findall(r"`(\w+\.h)`", live))
            public = {path.name for path in (source / name / "include").rglob("*.h")}
            with self.subTest(component=name):
                if live in ("Offline", "Types"):
                    self.assertEqual(set(), used, "the server includes this component")
                elif live == "Yes":
                    self.assertTrue(used, "no server file includes this component")
                elif live.startswith("Partly: all but "):
                    self.assertEqual(public - named, used)
                else:
                    self.assertTrue(live.startswith("Partly: "), f"unknown value: {live}")
                    self.assertEqual(named, used)

    @staticmethod
    def catalogue() -> tuple[list[str], list[list[str]]]:
        """Return the component names and the four cells of every component's CATALOG.md row.

        Only those rows start with a name in backquotes; the table of copied game rules has none.
        """
        folder = Path(__file__).resolve().parents[1] / "src/components"
        names = (folder / "standalone.txt").read_text(encoding="utf-8").splitlines()
        lines = (folder / "CATALOG.md").read_text(encoding="utf-8").splitlines()
        rows = [[cell.strip() for cell in line.strip("|").split("|")] for line in lines
            if line.startswith("| `")]
        return names, [[row[0].strip("`"), *row[1:]] for row in rows]

    def test_header_only_dependencies_cannot_escape_standalone_checks(self) -> None:
        components, owners, _ = self.manifest("first|0|A|||\nsecond|2|B|||private.h")
        probe = self.build / "probe.o"
        (self.build / "probe.o.d").write_text("probe.o: ../src/private.h\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "private.h"):
            graph.observe_dependencies(
                self.source, components, owners, {}, {probe: self.build}, {probe: "first"})

    def test_a_redirected_baseline_is_never_read_or_rewritten(self) -> None:
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        link = "first.cpp -> second include second.h"
        write_lines(directory / "first.txt", [link])
        redirected = directory / "second.txt"
        redirected.symlink_to(directory / "first.txt")
        observed = {"first": set(), "second": set()}
        with self.assertRaisesRegex(ValueError, "Refusing redirected baseline"):
            graph.update_baselines(directory, observed, None)

        with self.assertRaisesRegex(ValueError, "Refusing redirected baseline"):
            graph.check_baselines(directory, {"second": set()}, annotate=False)

        self.assertEqual(f"{link}\n", (directory / "first.txt").read_text(encoding="utf-8"))

    def test_baseline_lines_have_an_optional_reason(self) -> None:
        plain = "first.cpp -> second include second.h"
        explained = "first.cpp -> second symbol _Z4readi"
        content = f"\n{plain}  \n\n{explained} # reads the header, see issue #12 \n   \n"
        self.assertEqual(
            {plain: "", explained: "reads the header, see issue #12"},
            graph.parse_baseline(Path("first.txt"), content))

    def test_rejects_malformed_baseline_lines_by_file_and_line(self) -> None:
        link = "first.cpp -> second include second.h"
        for line, advice in (
            (f"{link} #", "Write the line as"),
            (f"{link} #   ", "Write the line as"),
            (f"{link}# no space before the mark", "Write the line as"),
            (f"{link} #no space after the mark", "Write the line as"),
            (f"{link}  # two spaces before the mark", "Write the line as"),
            (f"{link} reason without a mark", "Write the line as"),
            (f" {link}", "Write the line as"),
            ("first.cpp second include second.h", "Write the line as"),
            ("first.cpp -> second call second_fn", "Write the line as"),
            ("# only a reason", "Write the line as"),
            (f"{link} # {graph.REASON_PLACEHOLDER}", "Replace <reason> with a short reason"),
        ):
            with self.subTest(line=line):
                build_arg = self.write_two_groups(
                    ["first.cpp -> second symbol kept_fn", line], [])
                with mock.patch.object(graph, "symbol_edges", return_value=set()):
                    caught, _, _ = self._run_main_expecting_exit([build_arg])

                message = str(caught)
                self.assertIn(f"src/components/baselines/first.txt:2: {line.rstrip()}", message)
                self.assertIn(advice, message)

    def test_a_baseline_in_another_encoding_is_named(self) -> None:
        link = "first.cpp -> second symbol kept_fn"
        revision = self.prepare_revision({"first": [link], "second": []})
        build_arg = self.write_two_groups([link], [])
        baseline = self.source / "components" / "baselines" / "first.txt"
        saved = f"{link} # reads Th\u00e9oden's save\n".encode("cp1252")
        baseline.write_bytes(saved)
        for arguments in ([build_arg], [build_arg, "--update"], ["--base", revision]):
            with self.subTest(arguments=arguments):
                with mock.patch.object(graph, "symbol_edges", return_value=set()):
                    caught, _, _ = self._run_main_expecting_exit(arguments)

                self.assertEqual(
                    "src/components/baselines/first.txt: the file is not UTF-8. Save it as UTF-8.",
                    str(caught))
                self.assertEqual(saved, baseline.read_bytes())

    def test_base_reasons_are_read_whatever_faults_the_lines_have(self) -> None:
        link = "first.cpp -> second include second.h"
        for case_name, lines, reason in (
            ("first_of_a_duplicate", [f"{link} # reads the save", f"{link} # loads"],
             "reads the save"),
            ("duplicate_after_a_line_without_one", [link, f"{link} # loads"], "loads"),
            ("placeholder", [f"{link} # {graph.REASON_PLACEHOLDER}"], ""),
            ("placeholder_then_a_reason",
             [f"{link} # {graph.REASON_PLACEHOLDER}", f"{link} # loads"], "loads"),
            ("no_space_before_the_mark", [f"{link}# reads the save"], "reads the save"),
            ("no_space_around_the_mark", [f"{link}#reads the save"], "reads the save"),
        ):
            with self.subTest(case=case_name):
                content = "\n".join(lines)
                self.assertEqual({link: reason}, graph.read_base_reasons(content))

    @mock.patch.object(graph.subprocess, "check_output")
    def test_regenerating_or_renaming_a_baseline_does_not_allow_growth(
            self, listing: mock.Mock) -> None:
        old_link = "first.cpp -> second include old.h"
        new_link = "first.cpp -> second include new.h"
        base_answers = ["src/components/baselines/first.txt\n", f"{old_link}\n"]
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        original = directory / "first.txt"
        write_lines(original, [old_link, new_link])
        listing.side_effect = base_answers
        self.assert_base_check_fails("a" * 40)
        original.rename(directory / "second.txt")
        listing.side_effect = base_answers
        self.assert_base_check_fails("a" * 40)

    def assert_base_check_fails(self, revision: str) -> None:
        """Fail the test unless the base check finds a link recorded without a reason."""
        with contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaisesRegex(SystemExit, "legacy links need a reason"):
                graph.compare_revision(self.root, revision)

    def prepare_revision(self, entries: dict[str, list[str]]) -> str:
        """Commit entries as baselines in a real Git repository and return the commit ID."""
        environment = {
            key: value for key, value in os.environ.items() if not key.startswith("GIT_")}
        environment.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
        isolated = mock.patch.dict(os.environ, environment, clear=True)
        isolated.start()
        self.addCleanup(isolated.stop)
        subprocess.run(
            ["git", "init", "--template=", "--object-format=sha1", "-q", self.root], check=True)
        # Committed baselines, created by prepare_revision.
        self.baselines = self.source / "components" / "baselines"
        self.baselines.mkdir(parents=True)
        for owner, edges in entries.items():
            write_lines(self.baselines / f"{owner}.txt", edges)

        (self.source / "old.cpp").write_text("int main() {}\n", encoding="utf-8")
        (self.source / "old.h").write_text("int calculate();\n", encoding="utf-8")
        return self.commit_all()

    def commit_all(self) -> str:
        """Commit everything under src in this test's repository and return the commit ID."""
        subprocess.run(["git", "-C", self.root, "add", "src"], check=True)
        subprocess.run(
            ["git", "-C", self.root, "-c", "user.name=Test", "-c", "user.email=test@example.org",
             "-c", "commit.gpgSign=false", "-c", "core.hooksPath=/dev/null",
             "commit", "-qm", "Base"],
            check=True)
        head = subprocess.check_output(["git", "-C", self.root, "rev-parse", "HEAD"], text=True)
        return head.strip()

    def write_migrations(self, revision: str, *pairs: str) -> None:
        """Write pairs as the migration file for revision."""
        folder = self.baselines.parent / "migrations"
        folder.mkdir(exist_ok=True)
        write_lines(folder / f"{revision}.txt", pairs)

    def test_only_reviewed_relocations_can_replace_removed_edges(self) -> None:
        original = "old.cpp -> storage include disk.h"
        changed = "new.cpp -> storage include disk.h"
        before = "reader.cpp -> storage symbol _Z4readi"
        after = "reader.cpp -> storage symbol _Z4readl"
        moved = "writer.cpp -> storage include disk.h"
        incoming = "other.cpp -> session include writer.h"
        split = "other.cpp -> output include writer.h"
        revision = self.prepare_revision(
            {"session": [original, before, moved], "storage": [incoming]})
        (self.source / "old.cpp").rename(self.source / "new.cpp")
        subprocess.run(["git", "-C", self.root, "add", "src"], check=True)
        (self.baselines / "session.txt").write_text(f"{changed}\n{after}\n", encoding="utf-8")
        (self.baselines / "output.txt").write_text(moved + "\n", encoding="utf-8")
        (self.baselines / "storage.txt").write_text(split + "\n", encoding="utf-8")
        self.assert_base_check_fails(revision)

        pairs = [
            f"session {original} => session {changed}",
            f"session {before} => session {after}",
            f"session {moved} => output {moved}",
            f"storage {incoming} => storage {split}",
        ]
        self.write_migrations(revision, *pairs)
        graph.compare_revision(self.root, revision)
        self.write_migrations(revision, *pairs, pairs[0])
        with self.assertRaises(ValueError):
            graph.compare_revision(self.root, revision)

    def test_source_and_header_migrations_require_git_rename_evidence(self) -> None:
        original = "old.cpp -> storage include old.h"
        revision = self.prepare_revision({"session": [original]})
        for source, header, reason in (("new.cpp", "old.h", "Missing source rename"),
                                       ("old.cpp", "new.h", "Unrelated dependency")):
            changed = f"{source} -> storage include {header}"
            (self.baselines / "session.txt").write_text(changed + "\n", encoding="utf-8")
            self.write_migrations(revision, f"session {original} => session {changed}")
            with self.assertRaisesRegex(ValueError, reason):
                graph.compare_revision(self.root, revision)

        (self.source / "old.h").rename(self.source / "new.h")
        subprocess.run(["git", "-C", self.root, "add", "src"], check=True)
        graph.compare_revision(self.root, revision)

    def test_split_cannot_feed_an_existing_group_or_combine_two_owners(self) -> None:
        first = "caller.cpp -> storage include old.h"
        second = "other.cpp -> storage include old.h"
        revision = self.prepare_revision({"session": [first], "world": [second]})
        (self.baselines / "session.txt").write_text("", encoding="utf-8")
        (self.baselines / "world.txt").write_text(first + "\n", encoding="utf-8")
        self.write_migrations(revision, f"session {first} => world {first}")
        with self.assertRaisesRegex(ValueError, "Expected a split"):
            graph.compare_revision(self.root, revision)
        (self.baselines / "world.txt").write_text("", encoding="utf-8")
        (self.baselines / "new.txt").write_text(f"{first}\n{second}\n", encoding="utf-8")
        self.write_migrations(
            revision, f"session {first} => new {first}", f"world {second} => new {second}")
        with self.assertRaisesRegex(ValueError, "Expected a split"):
            graph.compare_revision(self.root, revision)

    @mock.patch.object(graph.subprocess, "check_output")
    def test_nested_backups_never_authorize_active_exceptions(self, listing: mock.Mock) -> None:
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        unapproved = "caller.cpp -> storage include disk.h\n"
        (directory / "session.txt").write_text(unapproved, encoding="utf-8")
        listing.side_effect = ["src/components/baselines/session.txt\n"
                               "src/components/baselines/archive/session.txt\n", "", unapproved]
        self.assert_base_check_fails("a" * 40)

    def test_data_members_cannot_replace_method_dependencies(self) -> None:
        self.assertFalse(graph.same_function("_ZN3Foo4readEi", "_ZN3Foo4readE"))

    def test_inactive_components_cannot_keep_old_allowances(self) -> None:
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        (directory / "retired.txt").write_text("stale\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Inactive"):
            graph.check_baseline_owners(directory, {"live": graph.Component(1, "B", frozenset())})

    def test_migrations_cannot_trade_deletions_for_unrelated_debt_or_growth(self) -> None:
        original = "caller.cpp -> storage symbol _Z4readi"
        changed = "caller.cpp -> storage symbol _Z4readl"
        another = "caller.cpp -> storage symbol _Z4readc"
        unrelated = "caller.cpp -> storage symbol _Z5writei"
        revision = self.prepare_revision({"session": [
            original,
            "retired.cpp -> storage include disk.h",
            "removed.cpp -> storage include disk.h",
        ]})
        pair = f"session {original} => session {changed}"
        for entries, pairs in (
            ([original, changed], [pair]),
            ([changed, another], [pair, f"session {original} => session {another}"]),
            ([unrelated], [f"session {original} => session {unrelated}"]),
            ([changed], [f"session {another} => session {changed}"]),
            ([changed], ["malformed"]),
            ([], [pair]),
        ):
            with self.subTest(entries=entries, pairs=pairs):
                write_lines(self.baselines / "session.txt", entries)
                self.write_migrations(revision, *pairs)
                with self.assertRaises(ValueError):
                    graph.compare_revision(self.root, revision)

        write_lines(self.baselines / "session.txt", [changed, unrelated])
        self.write_migrations(revision, pair)
        self.assert_base_check_fails(revision)

    def test_migrations_match_links_whatever_their_reasons(self) -> None:
        original = "caller.cpp -> storage symbol _Z4readi"
        changed = "caller.cpp -> storage symbol _Z4readl"
        revision = self.prepare_revision({"session": [f"{original} # reads the save"]})
        write_lines(self.baselines / "session.txt", [changed])
        self.assert_base_check_fails(revision)

        self.write_migrations(revision, f"session {original} => session {changed}")
        for recorded in (changed, f"{changed} # reads the save"):
            with self.subTest(recorded=recorded):
                write_lines(self.baselines / "session.txt", [recorded])
                graph.compare_revision(self.root, revision)

    def test_faults_already_in_the_base_can_be_repaired_and_blame_nobody_else(self) -> None:
        kept = "caller.cpp -> storage include disk.h # reads the save"
        twice = "caller.cpp -> storage symbol _Z4readi"
        unspaced = "reader.cpp -> storage include disk.h"
        faulty = [f"{twice} # reads the save", kept, f"{unspaced}# reads", f"{twice} # loads"]
        revision = self.prepare_revision({"session": faulty})
        added_link = "writer.cpp -> storage include disk.h"
        added = f"{added_link} # writes the save"
        repaired = [kept, f"{twice} # loads", f"{unspaced} # reads"]
        baseline = self.baselines / "session.txt"
        for case_name, lines in (
            ("unrelated", faulty),
            ("unrelated_new_link", [*faulty, added]),
            ("repaired", repaired),
        ):
            with self.subTest(case=case_name):
                write_lines(baseline, lines)
                self._run_main(["--base", revision])

        for case_name, lines, number in (
            ("another_malformed_line", [*faulty, "malformed"], 5),
            ("a_placeholder", [*faulty, f"{added_link} # {graph.REASON_PLACEHOLDER}"], 5),
        ):
            with self.subTest(case=case_name):
                write_lines(baseline, lines)
                caught, _, _ = self._run_main_expecting_exit(["--base", revision])
                self.assertIn(f"session.txt:{number}: {lines[-1]}", str(caught))

    def test_the_base_revision_may_hold_any_bytes(self) -> None:
        link = "caller.cpp -> storage include disk.h"
        self.prepare_revision({"session": [link]})
        baseline = self.baselines / "session.txt"
        baseline.write_bytes(f"{link} # reads Th\u00e9oden's save\n".encode() + b"\xff\n")
        revision = self.commit_all()
        write_lines(baseline, [f"{link} # reads the save"])
        # An ASCII locale makes Python decode a command's output as ASCII unless told otherwise.
        script = Path(graph.__file__).resolve()
        program = (
            "import sys, pathlib; sys.path.insert(0, sys.argv[1]); import component_graph; "
            "component_graph.compare_revision(pathlib.Path(sys.argv[2]), sys.argv[3])")
        environment = {
            **os.environ, "LC_ALL": "C", "PYTHONUTF8": "0", "PYTHONCOERCECLOCALE": "0"}
        result = subprocess.run(
            [sys.executable, "-c", program, script.parent, self.root, revision],
            capture_output=True, text=True, env=environment)
        self.assertEqual(0, result.returncode, result.stderr)

    def test_deleting_a_recorded_reason_fails_the_base_check(self) -> None:
        link = "caller.cpp -> storage include disk.h"
        revision = self.prepare_revision({"session": [f"{link} # reads the save"]})
        write_lines(self.baselines / "session.txt", [link])
        caught, stdout, _ = self._run_main_expecting_exit(["--base", revision])
        self.assertIn("1 legacy links need a reason", str(caught))
        self.assertIn(f"session.txt:\n{link} # <reason>\n", stdout)
        self.assertIn("new, or their reason was deleted", stdout)

    def test_editing_a_reason_is_not_growth(self) -> None:
        link = "caller.cpp -> storage include disk.h"
        other = "caller.cpp -> storage symbol _Z4readi"
        revision = self.prepare_revision({"session": [link, f"{other} # reads the save"]})
        write_lines(
            self.baselines / "session.txt",
            [f"{link} # needs the disk types", f"{other} # reads the player's save"])
        self.assertEqual({}, graph.baseline_growth(self.root, revision))

    def test_cmake_rejects_a_forbidden_source_in_a_nested_object_library(self) -> None:
        guards = Path(__file__).resolve().parents[1] / "src/cmake/RotsGuards.cmake"
        (self.source / "harness").mkdir()
        (self.source / "harness/CMakeLists.txt").write_text(
            "add_library(nested OBJECT forbidden.cpp)\n", encoding="utf-8")
        (self.source / "harness/forbidden.cpp").touch()
        (self.source / "main.cpp").touch()
        (self.source / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.18)\nproject(guard LANGUAGES NONE)\n"
            f'include("{guards}")\nadd_subdirectory(harness)\n'
            "add_executable(server main.cpp $<TARGET_OBJECTS:nested>)\n"
            "rots_guard_binary(server harness)\n", encoding="utf-8")
        result = subprocess.run(["cmake", "-S", self.source, "-B", self.build],
                                capture_output=True, text=True)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("server reaches forbidden.cpp through nested", result.stderr)

    def test_symbol_check_rejects_missing_and_forbidden_names(self) -> None:
        script = Path(__file__).resolve().parents[1] / "src/cmake/check_binary_symbols.cmake"
        fake_nm = self.build / "nm"
        fake_nm.write_text("#!/bin/sh\necho 'run_the_game() harness::entry()'\n", encoding="utf-8")
        fake_nm.chmod(0o700)
        for required, forbidden, expected in (
            ("run_the_game(", "rotstool::", ""),
            ("run_the_game(", "harness::,rotstool::", "contains forbidden symbol"),
            ("rotstool::", "harness::", "lacks required symbol"),
        ):
            with self.subTest(required=required, forbidden=forbidden):
                result = subprocess.run([
                    "cmake", f"-DNM={fake_nm}", "-DBINARY=server", f"-DREQUIRED_SYMBOLS={required}",
                    f"-DFORBIDDEN_PATTERNS={forbidden}", "-P", script,
                ], capture_output=True, text=True)
                self.assertEqual(result.returncode == 0, not expected, result.stderr)
                self.assertIn(expected, result.stderr)

    def test_make_inventory_retains_duplicates_and_detects_flag_or_source_drift(self) -> None:
        manifest = "SOURCES := one.cpp two.cpp\nROTS_CPPFLAGS := -Ione\nROTS_CXXFLAGS := -m32\n"
        expected = parity.inventory(manifest)
        reordered = manifest.replace("one.cpp two.cpp", "two.cpp one.cpp")
        self.assertEqual(expected, parity.inventory(reordered))
        for token in ("one.cpp", "-Ione", "-m32"):
            with self.subTest(token=token):
                duplicated = manifest.replace(token, f"{token} {token}")
                self.assertNotEqual(expected, parity.inventory(duplicated))
                removed = manifest.replace(token, "")
                self.assertNotEqual(expected, parity.inventory(removed))

        with self.assertRaises(ValueError):
            parity.inventory("SOURCES = $(NOT_EXPANDED)")

    def test_make_links_the_components_only_through_a_fresh_archive(self) -> None:
        source = Path(__file__).resolve().parents[1] / "src"
        output = subprocess.check_output(["make", "-C", source, "-Bn", "all"], text=True)
        commands = [shlex.split(line) for line in output.splitlines()]
        archive = "libcomponents.a"
        removal = commands.index(["rm", "-f", archive])
        creation = commands[removal + 1]
        self.assertEqual(["ar", "qcs", archive], creation[:3])
        component_objects = set(creation[3:])
        self.assertIn("json/json_utils.o", component_objects)
        [link] = [command for command in commands if "-rdynamic" in command]
        self.assertIn("comm.o", link)
        self.assertIn(archive, link)
        self.assertEqual(set(), component_objects.intersection(link))

    def test_make_rebuilds_the_archive_when_a_component_list_changes(self) -> None:
        source = Path(__file__).resolve().parents[1] / "src"
        database = subprocess.check_output(["make", "-C", source, "-pn", "all"], text=True)
        lines = database.splitlines()
        [rule] = [line for line in lines if line.startswith("libcomponents.a:")]
        prerequisites = set(rule.split()[1:])
        component_lists = {
            str(path.relative_to(source)) for path in source.glob("*/component.mk")}
        self.assertIn("json/component.mk", component_lists)
        self.assertEqual(set(), component_lists - prerequisites)
        self.assertIn("Makefile", prerequisites)

    def test_optimization_levels_name_every_source_that_the_builds_treat_differently(self) -> None:
        cmake_commands = [
            "g++ -O2 -g -o json.o -c /work/src/json/json_reader.cpp",
            "g++ -g -o banker.o -c /work/src/mob_progs/banker.cpp",
        ]
        make_commands = [
            "g++ -g -c json/json_reader.cpp -o json/json_reader.o",
            "g++ -O0 -O2 -g -c mob_progs/banker.cpp -o mob_progs/banker.o",
        ]
        sources = ["json/json_reader.cpp", "mob_progs/banker.cpp"]
        cmake_levels = parity.optimization_levels(cmake_commands, sources)
        make_levels = parity.optimization_levels(make_commands, sources)
        self.assertEqual({"json/json_reader.cpp": "-O2", "mob_progs/banker.cpp": "-O0"}, cmake_levels)
        # The last option wins, as it does in the compiler.
        self.assertEqual({"json/json_reader.cpp": "-O0", "mob_progs/banker.cpp": "-O2"}, make_levels)

    def test_optimization_levels_ignore_the_copies_compiled_for_tests(self) -> None:
        production = "g++ -O2 -g -o banker.o -c /work/src/mob_progs/banker.cpp"
        for_tests = "g++ -DTESTING -g -o test_banker.o -c /work/src/mob_progs/banker.cpp"
        sources = ["mob_progs/banker.cpp"]
        for commands in ([production, for_tests], [for_tests, production]):
            with self.subTest(commands=commands):
                self.assertEqual({"mob_progs/banker.cpp": "-O2"},
                                 parity.optimization_levels(commands, sources))
        with self.assertRaisesRegex(ValueError, "banker.cpp"):
            parity.optimization_levels([for_tests], sources)

    def test_optimization_levels_reject_a_source_that_no_command_compiles(self) -> None:
        with self.assertRaisesRegex(ValueError, "zone.cpp"):
            parity.optimization_levels(["g++ -c otherzone.cpp -o otherzone.o"], ["zone.cpp"])

    def _run_main(self, argv: Sequence[str]) -> tuple[str, str]:
        """Run component_graph.main at this test's root; return captured stdout and stderr."""
        stdout = io.StringIO()
        stderr = io.StringIO()
        fake_script = str(self.root / "scripts" / "component_graph.py")
        with mock.patch.object(graph, "__file__", fake_script):
            with contextlib.redirect_stdout(stdout):
                with contextlib.redirect_stderr(stderr):
                    graph.main(argv)

        stdout_text = stdout.getvalue()
        stderr_text = stderr.getvalue()
        return stdout_text, stderr_text

    def _run_main_expecting_exit(self, argv: Sequence[str]) -> tuple[SystemExit, str, str]:
        """Run component_graph.main expecting SystemExit and return the exception and output."""
        stdout = io.StringIO()
        stderr = io.StringIO()
        fake_script = str(self.root / "scripts" / "component_graph.py")
        with mock.patch.object(graph, "__file__", fake_script):
            with contextlib.redirect_stdout(stdout):
                with contextlib.redirect_stderr(stderr):
                    with self.assertRaises(SystemExit) as caught:
                        graph.main(argv)

        stdout_text = stdout.getvalue()
        stderr_text = stderr.getvalue()
        return caught.exception, stdout_text, stderr_text

    def _write_build_fixture(
        self,
        manifest_text: str,
        sources: Iterable[str],
        baselines: Mapping[str, Iterable[str]],
        probes: Mapping[str, str] | None = None,
    ) -> dict[str, Path]:
        """Write components.txt, compile_commands.json, depfiles, and baselines for main() tests.

        Return object (.o) paths keyed by source name or probe name.
        """
        (self.build / "components.txt").write_text(manifest_text, encoding="utf-8")
        directory = str(self.build)
        entries = []
        outputs: dict[str, Path] = {}
        for source_name in sources:
            object_name = f"{source_name.replace('/', '_')}.o"
            output_path = self.build / object_name
            entries.append({
                "directory": directory,
                "file": f"../src/{source_name}",
                "command": f"c++ -o {object_name}",
            })
            depfile = output_path.with_suffix(".o.d")
            depfile.write_text(f"{object_name}: ../src/{source_name}\n", encoding="utf-8")
            outputs[source_name] = output_path

        if probes is not None:
            for probe_name, component_name in probes.items():
                object_name = f"{probe_name}.o"
                output_path = self.build / object_name
                entries.append({
                    "directory": directory,
                    "file": f"header_checks/{component_name}-{probe_name}.cpp",
                    "command": f"c++ -o {object_name}",
                })
                depfile = output_path.with_suffix(".o.d")
                depfile.write_text(f"{object_name}:\n", encoding="utf-8")
                outputs[probe_name] = output_path

        database = self.build / "compile_commands.json"
        content = json.dumps(entries)
        database.write_text(content, encoding="utf-8")

        baseline_directory = self.source / "components" / "baselines"
        if baseline_directory.is_symlink():
            baseline_directory.unlink()
        elif baseline_directory.exists():
            for existing in baseline_directory.iterdir():
                existing.unlink()

        baseline_directory.mkdir(parents=True, exist_ok=True)
        for owner, edges in baselines.items():
            write_lines(baseline_directory / f"{owner}.txt", edges)

        return outputs

    def test_cli_rejects_invalid_flag_combinations_without_writing_baselines(self) -> None:
        manifest_text = "first|1|B|first.cpp|||\n"
        self._write_build_fixture(manifest_text, ("first.cpp",), {"first": ["preserved"]})
        baseline_file = self.source / "components" / "baselines" / "first.txt"
        build_arg = str(self.build)
        sha = "a" * 40
        cases = (
            ([], "provide a build directory or --base"),
            (["--update"], "--update requires a build tree"),
            (["--update", "--base", sha, build_arg], "--base"),
            (["--update", "--base", "", build_arg], "--base"),
            (["--reason", "times the pulse", build_arg], "--reason requires --update"),
            (["--reason", "times the pulse", "--base", sha], "--reason requires --update"),
            (["--update", "--reason", "", build_arg], "--reason must be"),
            (["--update", "--reason", "   ", build_arg], "--reason must be"),
            (["--update", "--reason", "first\nsecond", build_arg], "--reason must be"),
            (["--update", "--reason", "one line\n", build_arg], "--reason must be"),
            (["--update", "--reason", graph.REASON_PLACEHOLDER, build_arg], "--reason must be"),
        )
        empty_symbols: set[tuple[str, str, str]] = set()
        with mock.patch.object(graph, "symbol_edges", return_value=empty_symbols):
            for argv, expected_error in cases:
                with self.subTest(argv=argv):
                    caught, _, stderr = self._run_main_expecting_exit(argv)
                    self.assertEqual(2, caught.code)
                    self.assertIn(expected_error, stderr)

        self.assertEqual("preserved\n", baseline_file.read_text(encoding="utf-8"))

    def write_two_groups(self, first: Iterable[str], second: Iterable[str]) -> str:
        """Write a build of two legacy groups with these baselines and return its path."""
        manifest_text = (
            "first|1|B|first.cpp|||\n"
            "second|1|B|second.cpp|||\n"
        )
        self._write_build_fixture(
            manifest_text, ("first.cpp", "second.cpp"), {"first": first, "second": second})
        return str(self.build)

    def read_baseline_file(self, group: str) -> str:
        """Return the text of group's baseline."""
        path = self.source / "components" / "baselines" / f"{group}.txt"
        return path.read_text(encoding="utf-8")

    @mock.patch.object(graph, "symbol_edges")
    def test_an_unrecorded_link_fails_and_prints_the_line_to_add(
            self, symbol_edges_mock: mock.Mock) -> None:
        build_arg = self.write_two_groups(["first.cpp -> second symbol kept_fn"], [])
        symbol_edges_mock.return_value = {
            ("first.cpp", "second.cpp", "kept_fn"),
            ("first.cpp", "second.cpp", "b_fn"),
            ("first.cpp", "second.cpp", "a_fn"),
            ("second.cpp", "first.cpp", "c_fn"),
        }
        caught, stdout, _ = self._run_main_expecting_exit([build_arg])
        self.assertEqual("3 new legacy links are not recorded", str(caught))
        self.assertIn(
            "src/components/baselines/first.txt:\n"
            "first.cpp -> second symbol a_fn # <reason>\n"
            "first.cpp -> second symbol b_fn # <reason>\n"
            "\n"
            "src/components/baselines/second.txt:\n"
            "second.cpp -> first symbol c_fn # <reason>\n",
            stdout)
        self.assertIn("in sorted order", stdout)
        # Pasted as printed, the command is refused, because the placeholder is not a reason.
        self.assertIn(
            'python3 scripts/component_graph.py build --update --reason "<reason>"\n', stdout)
        self.assertNotIn("kept_fn", stdout)

    @mock.patch.object(graph, "symbol_edges")
    def test_a_link_recorded_with_a_reason_passes_both_checks(
            self, symbol_edges_mock: mock.Mock) -> None:
        link = "first.cpp -> second symbol added_fn"
        revision = self.prepare_revision({"first": [], "second": []})
        symbol_edges_mock.return_value = {("first.cpp", "second.cpp", "added_fn")}

        build_arg = self.write_two_groups([f"{link} # times the pulse"], [])
        stdout, _ = self._run_main([build_arg, "--base", revision, "--annotate"])
        self.assertEqual("2 production objects, 1 legacy exceptions\n", stdout)

        self.write_two_groups([link], [])
        self._run_main([build_arg])
        caught, stdout, _ = self._run_main_expecting_exit([build_arg, "--base", revision])
        self.assertIn("1 legacy links need a reason", str(caught))
        self.assertIn(f"src/components/baselines/first.txt:\n{link} # <reason>\n", stdout)

    @mock.patch.object(graph, "symbol_edges")
    def test_a_recorded_link_that_is_gone_only_warns(
            self, symbol_edges_mock: mock.Mock) -> None:
        build_arg = self.write_two_groups(
            ["first.cpp -> second symbol old_fn # times the pulse"],
            ["second.cpp -> first symbol gone_fn"])
        symbol_edges_mock.return_value = set()
        stdout, _ = self._run_main([build_arg])
        self.assertIn("first.txt: stale first.cpp -> second symbol old_fn\n", stdout)
        self.assertIn("second.txt: stale second.cpp -> first symbol gone_fn\n", stdout)
        self.assertIn("warning: 2 lines above can be deleted", stdout)

    @mock.patch.object(graph, "symbol_edges")
    def test_a_link_recorded_twice_only_warns_in_the_build_check(
            self, symbol_edges_mock: mock.Mock) -> None:
        link = "first.cpp -> second symbol b_fn"
        other = "first.cpp -> second symbol c_fn"
        added = "first.cpp -> second symbol a_fn"
        # Two pull requests recorded link, one in sorted order and one at the end. Git merges
        # them without a conflict.
        merged = [f"{link} # times the pulse", other, f"{link} # reads the clock"]
        revision = self.prepare_revision({"first": merged, "second": []})
        symbols = {("first.cpp", "second.cpp", "b_fn"), ("first.cpp", "second.cpp", "c_fn")}
        symbol_edges_mock.return_value = symbols
        build_arg = self.write_two_groups(merged, [])
        base_stdout, _ = self._run_main(["--base", revision])
        self.assertEqual("", base_stdout)

        stdout, _ = self._run_main([build_arg, "--annotate"])
        self.assertIn(
            f"src/components/baselines/first.txt:3: {merged[2]}\n"
            "  Line 1 records the same link. Delete one of the two lines.\n",
            stdout)
        self.assertIn("\n::warning title=Legacy component links::1 lines in ", stdout)

        self.write_two_groups(merged[:2], [])
        repaired_stdout, _ = self._run_main([build_arg, "--base", revision])
        self.assertEqual("2 production objects, 2 legacy exceptions\n", repaired_stdout)

        symbol_edges_mock.return_value = symbols | {("first.cpp", "second.cpp", "a_fn")}
        self.write_two_groups([f"{added} # prints the prompt", *merged], [])
        self._run_main([build_arg, "--base", revision])

    @mock.patch.object(graph, "symbol_edges")
    def test_update_writes_a_repeated_link_once_with_its_first_reason(
            self, symbol_edges_mock: mock.Mock) -> None:
        link = "first.cpp -> second symbol kept_fn"
        build_arg = self.write_two_groups(
            [link, f"{link} # times the pulse", f"{link} # reads the clock"], [])
        symbol_edges_mock.return_value = {("first.cpp", "second.cpp", "kept_fn")}
        self._run_main([build_arg, "--update"])
        self.assertEqual(f"{link} # times the pulse\n", self.read_baseline_file("first"))

    @mock.patch.object(graph, "symbol_edges")
    def test_annotate_reports_new_links_as_an_error_and_surplus_lines_as_a_warning(
            self, symbol_edges_mock: mock.Mock) -> None:
        kept = "first.cpp -> second symbol kept_fn"
        stale = "first.cpp -> second symbol old_fn"
        kept_symbol = ("first.cpp", "second.cpp", "kept_fn")
        new_symbols = {("first.cpp", "second.cpp", "a_fn"), ("second.cpp", "first.cpp", "b_fn")}
        warning = (
            "::warning title=Legacy component links::2 lines in src/components/baselines can be "
            "deleted. Their links are gone or recorded twice. This step's log lists them.")
        error = (
            "::error title=Legacy component links::2 new links are not recorded in "
            "src/components/baselines. This step's log has the lines to add.")
        for case_name, recorded, symbols, expected in (
            ("clean", [kept], {kept_symbol}, []),
            ("surplus", [kept, stale, kept], {kept_symbol}, [warning]),
            ("new", [kept], {kept_symbol} | new_symbols, [error]),
            ("both", [kept, stale, kept], {kept_symbol} | new_symbols, [warning, error]),
        ):
            with self.subTest(case=case_name):
                build_arg = self.write_two_groups(recorded, [])
                symbol_edges_mock.return_value = symbols
                run = self._run_main
                if error in expected:
                    run = self._run_main_expecting_exit

                # Both end with stdout and stderr. A failing run puts its exit before them.
                *_, plain_stdout, _ = run([build_arg])
                self.assertNotIn("::", plain_stdout)
                *_, annotated_stdout, _ = run([build_arg, "--annotate"])
                # GitHub reads a workflow command only at the start of a line.
                lines = annotated_stdout.splitlines()
                self.assertEqual(expected, [line for line in lines if line.startswith("::")])

    @mock.patch.object(graph, "symbol_edges")
    def test_update_keeps_reasons_and_needs_one_for_new_links(
            self, symbol_edges_mock: mock.Mock) -> None:
        plain = "first.cpp -> second symbol plain_fn"
        explained = "first.cpp -> second symbol kept_fn # reads the clock"
        gone = "second.cpp -> first symbol gone_fn # prints the prompt"
        build_arg = self.write_two_groups([explained, plain], [gone])
        original = self.read_baseline_file("first")
        kept_symbols = {
            ("first.cpp", "second.cpp", "plain_fn"), ("first.cpp", "second.cpp", "kept_fn")}

        symbol_edges_mock.return_value = kept_symbols | {("first.cpp", "second.cpp", "added_fn")}
        caught, stdout, _ = self._run_main_expecting_exit([build_arg, "--update"])
        self.assertIn("--reason", str(caught))
        self.assertIn("first.cpp -> second symbol added_fn # <reason>\n", stdout)
        self.assertEqual(original, self.read_baseline_file("first"))
        self.assertEqual(f"{gone}\n", self.read_baseline_file("second"))

        self._run_main([build_arg, "--update", "--reason", " times the pulse "])
        self.assertEqual(
            f"first.cpp -> second symbol added_fn # times the pulse\n{original}",
            self.read_baseline_file("first"))
        self.assertEqual("", self.read_baseline_file("second"))

        symbol_edges_mock.return_value = kept_symbols
        self._run_main([build_arg, "--update"])
        self.assertEqual(original, self.read_baseline_file("first"))

    @mock.patch.object(graph, "symbol_edges")
    def test_default_build_mode_still_hard_fails_on_tier_a_structural_and_security_violations(
            self, symbol_edges_mock: mock.Mock) -> None:
        manifest_text = (
            "standalone|0|A|standalone/api.cpp|internal||\n"
            "internal|0|A||||\n"
            "first|1|B|first.cpp|standalone||\n"
            "second|1|B|second.cpp|||\n"
        )
        build_arg = str(self.build)
        drifted_symbols = {("first.cpp", "second.cpp", "legacy_drift")}

        with self.subTest(case="undeclared_tier_b_to_tier_a"):
            self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": []},
            )
            symbol_edges_mock.return_value = drifted_symbols | {
                ("second.cpp", "standalone/api.cpp", "standalone_fn"),
            }
            with self.assertRaisesRegex(ValueError, "Undeclared dependency"):
                self._run_main([build_arg])

        with self.subTest(case="undeclared_tier_a_to_tier_b"):
            self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": []},
            )
            symbol_edges_mock.return_value = drifted_symbols | {
                ("standalone/api.cpp", "first.cpp", "legacy_fn"),
            }
            with self.assertRaisesRegex(ValueError, "Undeclared dependency"):
                self._run_main([build_arg])

        with self.subTest(case="private_tier_a_header_leak"):
            outputs = self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": []},
            )
            depfile = outputs["first.cpp"].with_suffix(".o.d")
            depfile.write_text(
                "first.cpp.o: ../src/first.cpp ../src/standalone/private.h\n",
                encoding="utf-8",
            )
            symbol_edges_mock.return_value = drifted_symbols
            with self.assertRaisesRegex(ValueError, "standalone/private.h"):
                self._run_main([build_arg])

        with self.subTest(case="header_probe_private_leak"):
            outputs = self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": []},
                probes={"public_header": "standalone"},
            )
            depfile = outputs["public_header"].with_suffix(".o.d")
            depfile.write_text(
                "public_header.o: ../src/internal/include/rots/internal/internal.h\n",
                encoding="utf-8",
            )
            symbol_edges_mock.return_value = drifted_symbols
            with self.assertRaisesRegex(ValueError, "internal.h"):
                self._run_main([build_arg])

        with self.subTest(case="unowned_target_file"):
            outputs = self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": []},
            )
            depfile = outputs["first.cpp"].with_suffix(".o.d")
            depfile.write_text(
                "first.cpp.o: ../src/first.cpp ../src/unowned.h\n",
                encoding="utf-8",
            )
            symbol_edges_mock.return_value = drifted_symbols
            with self.assertRaisesRegex(ValueError, "unowned.h"):
                self._run_main([build_arg])

        with self.subTest(case="inactive_legacy_baseline"):
            self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": [], "standalone": ["stale"]},
            )
            symbol_edges_mock.return_value = drifted_symbols
            with self.assertRaisesRegex(ValueError, "Inactive legacy baseline"):
                self._run_main([build_arg])

        with self.subTest(case="symlinked_baseline"):
            self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"first": [], "second": []},
            )
            outside = self.root / "outside.txt"
            outside.write_text("", encoding="utf-8")
            first_baseline = self.source / "components" / "baselines" / "first.txt"
            first_baseline.unlink()
            first_baseline.symlink_to(outside)
            symbol_edges_mock.return_value = drifted_symbols
            with self.assertRaisesRegex(ValueError, "Refusing redirected baseline"):
                self._run_main([build_arg])

        with self.subTest(case="symlinked_baselines_directory_with_zero_tier_b"):
            self._write_build_fixture(
                "standalone|0|A|standalone/api.cpp|||\n",
                ("standalone/api.cpp",),
                {},
            )
            empty_target = self.root / "empty_build_baselines"
            empty_target.mkdir()
            baseline_directory = self.source / "components" / "baselines"
            baseline_directory.rmdir()
            baseline_directory.symlink_to(empty_target)
            symbol_edges_mock.return_value = set()
            with self.assertRaisesRegex(ValueError, "Refusing redirected baseline"):
                self._run_main([build_arg])

        with self.subTest(case="missing_active_baseline"):
            self._write_build_fixture(
                manifest_text,
                ("standalone/api.cpp", "first.cpp", "second.cpp"),
                {"second": []},
            )
            symbol_edges_mock.return_value = drifted_symbols
            with self.assertRaises(FileNotFoundError):
                self._run_main([build_arg])

    def test_base_mode_lists_every_new_link_without_a_reason(self) -> None:
        migrated_before = "reader.cpp -> storage symbol _Z4readi"
        migrated_after = "reader.cpp -> storage symbol _Z4readl"
        explained = "b.cpp -> storage include disk.h"
        extra_late = "z.cpp -> storage include disk.h"
        extra_early = "a.cpp -> storage include disk.h"
        revision = self.prepare_revision({"session": [migrated_before]})

        with mock.patch.object(graph.subprocess, "check_output", return_value=""):
            self.assertEqual({}, graph.baseline_growth(self.root, revision))

        self.assertEqual({}, graph.baseline_growth(self.root, revision))
        clean_stdout, _ = self._run_main(["--base", revision])
        self.assertEqual("", clean_stdout)

        write_lines(
            self.baselines / "session.txt",
            [migrated_after, extra_late, f"{explained} # reads the save", extra_early])
        self.write_migrations(
            revision, f"session {migrated_before} => session {migrated_after}")
        self.assertEqual(
            {"session": {extra_early, extra_late}}, graph.baseline_growth(self.root, revision))

        caught, stdout, _ = self._run_main_expecting_exit(["--base", revision])
        self.assertEqual(f"2 legacy links need a reason, compared with {revision}", str(caught))
        self.assertIn(
            "src/components/baselines/session.txt:\n"
            f"{extra_early} # <reason>\n"
            f"{extra_late} # <reason>\n\n",
            stdout)

    def test_default_base_mode_still_hard_fails_on_invalid_sha_migrations_and_symlinks(
            self) -> None:
        original = "old.cpp -> storage include old.h"
        revision = self.prepare_revision({"session": [original]})
        build_arg = str(self.build)

        for bad_sha in ("", "0" * 40, "abc123", "g" * 40):
            with self.subTest(sha=bad_sha):
                with self.assertRaisesRegex(ValueError, "nonzero base commit SHA"):
                    self._run_main(["--base", bad_sha])

        with self.subTest(case="empty_base_with_build_arg"):
            with self.assertRaisesRegex(ValueError, "nonzero base commit SHA"):
                self._run_main([build_arg, "--base", ""])

        migration_folder = self.baselines.parent / "migrations"
        migration_file = migration_folder / f"{revision}.txt"

        with self.subTest(case="malformed_migration"):
            write_lines(self.baselines / "session.txt", ["new.cpp -> storage include old.h"])
            self.write_migrations(revision, "not a valid migration line")
            try:
                with self.assertRaisesRegex(
                        ValueError, "Expected a unique removed and added exception"):
                    self._run_main(["--base", revision])
            finally:
                migration_file.unlink(missing_ok=True)

        with self.subTest(case="forged_migration_missing_rename"):
            write_lines(self.baselines / "session.txt", ["new.cpp -> storage include old.h"])
            self.write_migrations(
                revision, f"session {original} => session new.cpp -> storage include old.h")
            try:
                with self.assertRaisesRegex(ValueError, "Missing source rename"):
                    self._run_main(["--base", revision])
            finally:
                migration_file.unlink(missing_ok=True)

        with self.subTest(case="symlinked_migration_file"):
            outside = self.root / "outside_migration.txt"
            outside.write_text("", encoding="utf-8")
            migration_folder.mkdir(exist_ok=True)
            migration_file.symlink_to(outside)
            try:
                with self.assertRaisesRegex(ValueError, "Refusing redirected migration"):
                    self._run_main(["--base", revision])
            finally:
                migration_file.unlink(missing_ok=True)

        with self.subTest(case="symlinked_migrations_directory"):
            outside_migrations = self.root / "outside_migrations"
            outside_migrations.mkdir()
            if migration_folder.exists():
                migration_folder.rmdir()

            migration_folder.symlink_to(outside_migrations)
            try:
                with self.assertRaisesRegex(ValueError, "Refusing redirected migration"):
                    self._run_main(["--base", revision])
            finally:
                migration_folder.unlink(missing_ok=True)

        with self.subTest(case="symlinked_baseline_file"):
            outside_baseline = self.root / "outside_baseline.txt"
            outside_baseline.write_text("", encoding="utf-8")
            session_file = self.baselines / "session.txt"
            session_file.unlink()
            session_file.symlink_to(outside_baseline)
            try:
                with self.assertRaisesRegex(ValueError, "Refusing redirected baseline"):
                    self._run_main(["--base", revision])
            finally:
                session_file.unlink(missing_ok=True)
                write_lines(session_file, [original])

        with self.subTest(case="symlinked_baselines_to_empty_directory"):
            empty_target = self.root / "empty_baselines"
            empty_target.mkdir()
            (self.baselines / "session.txt").unlink()
            self.baselines.rmdir()
            self.baselines.symlink_to(empty_target)
            with self.assertRaisesRegex(ValueError, "Refusing redirected baseline"):
                self._run_main(["--base", revision])

    @mock.patch.object(graph, "symbol_edges")
    def test_combined_build_and_base_flags_run_both_checks(
            self, symbol_edges_mock: mock.Mock) -> None:
        revision = self.prepare_revision({"first": []})
        build_arg = str(self.build)
        manifest_text = (
            "standalone|0|A|standalone/api.cpp|||\n"
            "first|1|B|first.cpp|||\n"
            "second|1|B|second.cpp|||\n"
        )
        self._write_build_fixture(
            manifest_text,
            ("standalone/api.cpp", "first.cpp", "second.cpp"),
            {"first": ["first.cpp -> second symbol added_fn # times the pulse"], "second": []},
        )

        with self.subTest(case="explained_growth_does_not_mask_tier_a_failure"):
            symbol_edges_mock.return_value = {
                ("first.cpp", "standalone/api.cpp", "undeclared_standalone"),
            }
            with self.assertRaisesRegex(ValueError, "Undeclared dependency"):
                self._run_main([build_arg, "--base", revision])

        with self.subTest(case="explained_growth_does_not_mask_an_unrecorded_link"):
            symbol_edges_mock.return_value = {("first.cpp", "second.cpp", "other_fn")}
            caught, _, _ = self._run_main_expecting_exit([build_arg, "--base", revision])
            self.assertIn("1 new legacy links are not recorded", str(caught))


if __name__ == "__main__":
    unittest.main()
