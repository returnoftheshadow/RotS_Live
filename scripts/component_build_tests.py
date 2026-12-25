"""Exercise the component checks with deliberately broken build inputs."""

import contextlib
import io
import json
import os
import re
import shlex
import subprocess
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

    def test_detects_both_growth_and_stale_allowances_and_rejects_redirection(self) -> None:
        baseline = self.root / "baselines" / "first.txt"
        self.assertEqual(0, graph.check_baseline(baseline, {"old"}, update=True))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(2, graph.check_baseline(baseline, {"new"}, update=False))

        link = baseline.with_name("second.txt")
        link.symlink_to(baseline)
        with self.assertRaises(ValueError):
            graph.check_baseline(link, {"new"}, update=True)
        self.assertEqual("old\n", baseline.read_text(encoding="utf-8"))

    @mock.patch.object(graph.subprocess, "check_output")
    def test_regenerating_or_renaming_a_baseline_does_not_allow_growth(
            self, listing: mock.Mock) -> None:
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        original = directory / "first.txt"
        original.write_text("old\nnew\n", encoding="utf-8")
        listing.side_effect = ["src/components/baselines/first.txt\n", "old\n"]
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, "a" * 40)
        original.rename(directory / "second.txt")
        listing.side_effect = ["src/components/baselines/first.txt\n", "old\n"]
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, "a" * 40)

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
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, revision)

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
        (directory / "session.txt").write_text("unapproved\n", encoding="utf-8")
        listing.side_effect = ["src/components/baselines/session.txt\n"
                               "src/components/baselines/archive/session.txt\n", "", "unapproved\n"]
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, "a" * 40)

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
            ([changed, unrelated], [pair]),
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
            (["--strict-legacy"], "provide a build directory or --base"),
            (["--update"], "--update requires a build tree"),
            (["--update", "--strict-legacy"], "--update requires a build tree"),
            (["--update", "--strict-legacy", build_arg], "--strict-legacy"),
            (["--update", "--base", sha, build_arg], "--base"),
            (["--update", "--base", "", build_arg], "--base"),
            (["--update", "--base", sha, "--strict-legacy", build_arg], "--strict-legacy"),
        )
        empty_symbols: set[tuple[str, str, str]] = set()
        with mock.patch.object(graph, "symbol_edges", return_value=empty_symbols):
            for argv, expected_error in cases:
                with self.subTest(argv=argv):
                    caught, _, stderr = self._run_main_expecting_exit(argv)
                    self.assertEqual(2, caught.code)
                    self.assertIn(expected_error, stderr)

        self.assertEqual("preserved\n", baseline_file.read_text(encoding="utf-8"))

    @mock.patch.object(graph, "symbol_edges")
    def test_build_mode_treats_tier_b_drift_as_advisory_by_default_and_fails_with_strict_legacy(
            self, symbol_edges_mock: mock.Mock) -> None:
        manifest_text = (
            "first|1|B|first.cpp|||\n"
            "second|1|B|second.cpp|||\n"
        )
        build_arg = str(self.build)
        cases = (
            ("new_only", {"first": [], "second": []},
             {("first.cpp", "second.cpp", "added_fn")}, 1,
             ["first.txt: new first.cpp -> second symbol added_fn"]),
            ("stale_only", {"first": ["first.cpp -> second symbol old_fn"], "second": []},
             set(), 1,
             ["first.txt: stale first.cpp -> second symbol old_fn"]),
            ("mixed", {"first": ["first.cpp -> second symbol old_fn"], "second": []},
             {("first.cpp", "second.cpp", "added_fn")}, 2,
             ["first.txt: new first.cpp -> second symbol added_fn",
              "first.txt: stale first.cpp -> second symbol old_fn"]),
            ("multi_component",
             {"first": [], "second": ["second.cpp -> first symbol gone_fn"]},
             {("first.cpp", "second.cpp", "added_fn")}, 2,
             ["first.txt: new first.cpp -> second symbol added_fn",
              "second.txt: stale second.cpp -> first symbol gone_fn"]),
        )
        for case_name, baseline_map, observed_symbols, expected_diffs, expected_lines in cases:
            with self.subTest(case=case_name):
                self._write_build_fixture(
                    manifest_text, ("first.cpp", "second.cpp"), baseline_map)
                symbol_edges_mock.return_value = observed_symbols

                stdout, _ = self._run_main([build_arg])
                for line in expected_lines:
                    self.assertIn(line, stdout)

                self.assertIn("2 production objects", stdout)
                self.assertIn(f"advisory: {expected_diffs} legacy baseline differences", stdout)
                self.assertIn("--strict-legacy", stdout)

                caught, captured, _ = self._run_main_expecting_exit(
                    [build_arg, "--strict-legacy"])
                self.assertEqual(
                    f"{expected_diffs} component baseline differences", str(caught))
                for line in expected_lines:
                    self.assertIn(line, captured)

                self.assertNotIn("advisory", captured.lower())

    @mock.patch.object(graph, "symbol_edges")
    def test_annotate_adds_one_github_warning_only_for_advisory_drift(
            self, symbol_edges_mock: mock.Mock) -> None:
        manifest_text = (
            "first|1|B|first.cpp|||\n"
            "second|1|B|second.cpp|||\n"
        )
        build_arg = str(self.build)
        self._write_build_fixture(
            manifest_text, ("first.cpp", "second.cpp"), {"first": [], "second": []})

        symbol_edges_mock.return_value = set()
        clean_stdout, _ = self._run_main([build_arg, "--annotate"])
        self.assertNotIn("::warning", clean_stdout)

        symbol_edges_mock.return_value = {
            ("first.cpp", "second.cpp", "a_fn"),
            ("first.cpp", "second.cpp", "b_fn"),
        }
        plain_stdout, _ = self._run_main([build_arg])
        self.assertNotIn("::warning", plain_stdout)

        annotated_stdout, _ = self._run_main([build_arg, "--annotate"])
        # GitHub reads a workflow command only at the start of a line.
        lines = annotated_stdout.splitlines()
        warnings = [line for line in lines if line.startswith("::warning ")]
        self.assertEqual(1, len(warnings))
        self.assertIn("::2 differences from src/components/baselines", warnings[0])

        _, strict_stdout, _ = self._run_main_expecting_exit(
            [build_arg, "--annotate", "--strict-legacy"])
        self.assertNotIn("::warning", strict_stdout)

    @mock.patch.object(graph, "symbol_edges")
    def test_build_mode_prints_no_advisory_when_clean_or_updating(
            self, symbol_edges_mock: mock.Mock) -> None:
        manifest_text = (
            "first|1|B|first.cpp|||\n"
            "second|1|B|second.cpp|||\n"
        )
        build_arg = str(self.build)
        self._write_build_fixture(
            manifest_text,
            ("first.cpp", "second.cpp"),
            {"first": ["first.cpp -> second symbol kept_fn"], "second": []},
        )
        symbol_edges_mock.return_value = {("first.cpp", "second.cpp", "kept_fn")}

        clean_stdout, _ = self._run_main([build_arg])
        self.assertIn("2 production objects, 1 legacy exceptions", clean_stdout)
        self.assertNotIn("advisory", clean_stdout.lower())
        self.assertNotIn("--strict-legacy", clean_stdout)

        symbol_edges_mock.return_value = {
            ("first.cpp", "second.cpp", "z_fn"),
            ("first.cpp", "second.cpp", "a_fn"),
        }
        update_stdout, _ = self._run_main([build_arg, "--update"])
        self.assertIn("2 production objects, 2 legacy exceptions", update_stdout)
        self.assertNotIn("advisory", update_stdout.lower())
        self.assertNotIn("--strict-legacy", update_stdout)
        updated_text = (self.source / "components" / "baselines" / "first.txt").read_text(
            encoding="utf-8")
        self.assertEqual(
            "first.cpp -> second symbol a_fn\nfirst.cpp -> second symbol z_fn\n",
            updated_text,
        )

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

    def test_baseline_growth_and_base_mode_advisory_vs_strict(self) -> None:
        migrated_before = "reader.cpp -> storage symbol _Z4readi"
        migrated_after = "reader.cpp -> storage symbol _Z4readl"
        extra_late = "z.cpp -> storage include disk.h"
        extra_early = "a.cpp -> storage include disk.h"
        revision = self.prepare_revision({"session": [migrated_before]})

        with mock.patch.object(graph.subprocess, "check_output", return_value=""):
            self.assertEqual(set(), graph.baseline_growth(self.root, revision))
            no_baseline_stdout, _ = self._run_main(["--base", revision])
            self.assertNotIn("advisory", no_baseline_stdout.lower())
            self.assertNotIn("--strict-legacy", no_baseline_stdout)

        self.assertEqual(set(), graph.baseline_growth(self.root, revision))
        clean_stdout, _ = self._run_main(["--base", revision])
        self.assertNotIn("advisory", clean_stdout.lower())
        self.assertNotIn("--strict-legacy", clean_stdout)

        write_lines(self.baselines / "session.txt", [migrated_after, extra_late, extra_early])
        self.write_migrations(
            revision, f"session {migrated_before} => session {migrated_after}")
        expected_growth = {f"session {extra_early}", f"session {extra_late}"}
        self.assertEqual(expected_growth, graph.baseline_growth(self.root, revision))

        advisory_stdout, _ = self._run_main(["--base", revision])
        first_line = f"advisory: new legacy exception against {revision}: session {extra_early}"
        second_line = f"advisory: new legacy exception against {revision}: session {extra_late}"
        self.assertIn(first_line, advisory_stdout)
        self.assertIn(second_line, advisory_stdout)
        self.assertLess(advisory_stdout.index(first_line), advisory_stdout.index(second_line))
        self.assertNotIn(migrated_after, advisory_stdout)
        self.assertIn(
            f"advisory: 2 new legacy exceptions against {revision}", advisory_stdout)
        self.assertIn("--strict-legacy", advisory_stdout)

        with self.assertRaisesRegex(ValueError, rf"2 new exceptions against {revision}"):
            self._run_main(["--base", revision, "--strict-legacy"])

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
    def test_combined_build_and_base_flags_keep_tier_a_hard_fail_after_advisory_base_growth(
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
            {"first": ["first.cpp -> second symbol baseline_growth"], "second": []},
        )

        with self.subTest(case="advisory_base_does_not_mask_tier_a_failure"):
            symbol_edges_mock.return_value = {
                ("first.cpp", "standalone/api.cpp", "undeclared_standalone"),
            }
            with self.assertRaisesRegex(ValueError, "Undeclared dependency"):
                self._run_main([build_arg, "--base", revision])

        with self.subTest(case="advisory_both_base_and_build_drift"):
            symbol_edges_mock.return_value = {
                ("first.cpp", "second.cpp", "other_legacy_drift"),
            }
            stdout, _ = self._run_main([build_arg, "--base", revision])
            self.assertIn(f"advisory: 1 new legacy exceptions against {revision}", stdout)
            self.assertIn("advisory: 2 legacy baseline differences", stdout)

        with self.subTest(case="strict_legacy_fails_on_base_growth"):
            with self.assertRaisesRegex(ValueError, rf"1 new exceptions against {revision}"):
                self._run_main([build_arg, "--base", revision, "--strict-legacy"])


if __name__ == "__main__":
    unittest.main()
