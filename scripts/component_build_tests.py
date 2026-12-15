"""Exercise the component checks with deliberately broken build inputs."""

import contextlib
import io
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import component_graph as graph
import makefile_parity as parity


class ComponentBuildTest(unittest.TestCase):
    """Test the same failure paths CI uses without compiling a server."""

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        self.build = self.root / "build"
        self.build.mkdir()
        self.source = self.root / "src"
        self.source.mkdir()

    def manifest(self, text):
        """Read one generated component map."""
        (self.build / "components.txt").write_text(text, encoding="utf-8")
        return graph.read_manifest(self.build)

    def configure_components(self, child_layer: int, parent_layer: int, *, cycle: bool = False):
        """Configure two tiny components using the production CMake helpers."""
        helpers = Path(__file__).resolve().parents[1] / "src/cmake"
        extra = "PUBLIC_DEPENDS caller" if cycle else ""
        for name, layer, options in (("provider", child_layer, extra),
                                     ("caller", parent_layer, "PUBLIC_DEPENDS provider PRIVATE_DEPENDS internal"),
                                     ("internal", 0, "")):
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

    def test_layer_and_visibility_reach_the_manifest_and_consumer(self):
        result = self.configure_components(1, 2)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertIn("caller|2|A|caller/source.cpp|provider,internal||provider",
                      (self.build / "manifest").read_text(encoding="utf-8"))
        subprocess.run(["cmake", "--build", self.build, "--target", "consumer"], check=True,
                       stdout=subprocess.PIPE, timeout=60)

    def test_cmake_rejects_upward_standalone_edges(self):
        result = self.configure_components(2, 1)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("Upward dependency", result.stderr)

    def test_cmake_rejects_recursive_component_imports(self):
        result = self.configure_components(1, 1, cycle=True)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("Cyclic dependency", result.stderr)

    def test_rejects_invalid_ownership_or_edges(self):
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

    def test_selects_only_production_objects_and_tracks_header_probes(self):
        entries = [
            {"directory": str(self.build), "file": "../src/unit.cpp", "command": "c++ -o unit.o"},
            {"directory": str(self.build), "file": "../src/unit.cpp", "command": "c++ -DTESTING -o test.o"},
            {"directory": str(self.build), "file": "header_checks/first-public.cpp", "command": "c++ -o probe.o"},
        ]
        database = self.build / "compile_commands.json"
        database.write_text(json.dumps(entries), encoding="utf-8")
        objects, _, probes = graph.read_objects(self.build, self.source, {"unit.cpp"})
        self.assertEqual(objects, {self.build / "unit.o": "unit.cpp"})
        self.assertEqual(probes, {self.build / "probe.o": "first"})
        with self.assertRaises(ValueError):
            graph.read_objects(self.build, self.source, {"absent.cpp"})

    def test_compiler_paths_are_relative_to_the_compile_directory(self):
        (self.build / "unit.o.d").write_text(
            "unit.o: ../src/unit.cpp \\\n ../src/with\\ spaces.h /usr/include/file.h\n", encoding="utf-8")
        self.assertEqual({"unit.cpp", "with spaces.h"},
                         graph.includes(self.build / "unit.o", self.source, self.build))

    @mock.patch.object(graph.subprocess, "check_output")
    def test_joins_symbol_references_and_only_baselines_legacy_edges(self, listing):
        listing.return_value = "first.o: call U\nsecond.o: call T 0 1\nsecond.o: unused B 0 8\n"
        objects = {Path("first.o"): "first.cpp", Path("second.o"): "second.cpp"}
        with mock.patch.object(graph, "includes", return_value=set()):
            for tier in ("A", "B"):
                components, owners, _ = self.manifest(
                    f"first|0|{tier}|first.cpp||\nsecond|0|B|second.cpp||")
                arguments = (self.source, components, owners, objects, dict.fromkeys(objects, self.build), {})
                if tier == "A":
                    with self.assertRaisesRegex(ValueError, "Undeclared dependency"):
                        graph.observe_dependencies(*arguments)
                else:
                    self.assertEqual({"first": {"first.cpp -> second symbol call"}},
                                     graph.observe_dependencies(*arguments))

    def test_only_public_headers_flow_through_a_dependency(self):
        components, owners, _ = self.manifest(
            "consumer|2|A|consumer.cpp|api||\napi|1|A|api.cpp|values,internal||values\n"
            "values|0|A|values.cpp|||\ninternal|0|A||||")
        output = self.build / "consumer.o"
        arguments = (self.source, components, owners, {output: "consumer.cpp"}, {output: self.build}, {})
        with mock.patch.object(graph, "symbol_edges", return_value=set()) as symbols:
            with mock.patch.object(graph, "includes", return_value={"values/include/rots/values/values.h"}):
                self.assertFalse(graph.observe_dependencies(*arguments))
                symbols.return_value = {("consumer.cpp", "values.cpp", "implementation")}
                with self.assertRaisesRegex(ValueError, "symbol implementation"):
                    graph.observe_dependencies(*arguments)
            symbols.return_value = set()
            for header in ("internal/include/rots/internal/internal.h", "values/private.h", "api/private.h"):
                with self.subTest(header=header), mock.patch.object(graph, "includes", return_value={header}):
                    with self.assertRaisesRegex(ValueError, "include " + header):
                        graph.observe_dependencies(*arguments)

    @mock.patch.object(graph, "symbol_edges", return_value=set())
    def test_header_probe_requires_public_edges_but_implementation_can_use_private_ones(self, _symbols):
        components, owners, _ = self.manifest(
            "api|1|A|api.cpp|values,internal||values\nvalues|0|A||||\ninternal|0|A||||")
        output = self.build / "api-public.o"
        arguments = (self.source, components, owners)
        directories = {output: self.build}
        with mock.patch.object(graph, "includes", return_value={"values/include/rots/values/values.h"}):
            self.assertFalse(graph.observe_dependencies(*arguments, {}, directories, {output: "api"}))
        with mock.patch.object(graph, "includes", return_value={"internal/include/rots/internal/internal.h"}):
            self.assertFalse(graph.observe_dependencies(*arguments, {output: "api.cpp"}, directories, {}))
            with self.assertRaisesRegex(ValueError, "internal.h"):
                graph.observe_dependencies(*arguments, {}, directories, {output: "api"})

    def test_native_inventory_covers_each_component_once(self):
        source = Path(__file__).resolve().parents[1] / "src"
        names = (source / "components/standalone.txt").read_text(encoding="utf-8").splitlines()
        self.assertTrue(names)
        self.assertCountEqual(names, [fragment.parent.name for fragment in source.glob("*/component.mk")])

    def test_header_only_dependencies_cannot_escape_standalone_checks(self):
        components, owners, _ = self.manifest("first|0|A|||\nsecond|2|B|||private.h")
        probe = self.build / "probe.o"
        (self.build / "probe.o.d").write_text("probe.o: ../src/private.h\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "private.h"):
            graph.observe_dependencies(self.source, components, owners, {}, {probe: self.build}, {probe: "first"})

    def test_detects_both_growth_and_stale_allowances_and_rejects_redirection(self):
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
    def test_regenerating_or_renaming_a_baseline_does_not_allow_growth(self, listing):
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
        """Commit a tiny base so comparisons exercise real Git paths and rename detection."""
        environment = {key: value for key, value in os.environ.items() if not key.startswith("GIT_")}
        environment.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
        isolated = mock.patch.dict(os.environ, environment, clear=True)
        isolated.start()
        self.addCleanup(isolated.stop)
        subprocess.run(["git", "init", "--template=", "--object-format=sha1", "-q", self.root], check=True)
        self.baselines = self.source / "components" / "baselines"
        self.baselines.mkdir(parents=True)
        for owner, edges in entries.items():
            (self.baselines / f"{owner}.txt").write_text("\n".join(edges) + "\n", encoding="utf-8")
        (self.source / "old.cpp").write_text("int main() {}\n", encoding="utf-8")
        (self.source / "old.h").write_text("int calculate();\n", encoding="utf-8")
        subprocess.run(["git", "-C", self.root, "add", "src"], check=True)
        subprocess.run(["git", "-C", self.root, "-c", "user.name=Test", "-c", "user.email=test@example.org",
                        "-c", "commit.gpgSign=false", "-c", "core.hooksPath=/dev/null", "commit", "-qm", "Base"],
                       check=True)
        return subprocess.check_output(["git", "-C", self.root, "rev-parse", "HEAD"], text=True).strip()

    def write_migrations(self, revision: str, *pairs: str) -> None:
        """Supply explicit old and new identities only for the requested base."""
        folder = self.baselines.parent / "migrations"
        folder.mkdir(exist_ok=True)
        (folder / f"{revision}.txt").write_text("\n".join(pairs) + "\n", encoding="utf-8")

    def test_only_reviewed_relocations_can_replace_removed_edges(self):
        original = "old.cpp -> storage include disk.h"
        changed = "new.cpp -> storage include disk.h"
        before = "reader.cpp -> storage symbol _Z4readi"
        after = "reader.cpp -> storage symbol _Z4readl"
        moved = "writer.cpp -> storage include disk.h"
        incoming = "other.cpp -> session include writer.h"
        split = "other.cpp -> output include writer.h"
        revision = self.prepare_revision({"session": [original, before, moved], "storage": [incoming]})
        (self.source / "old.cpp").rename(self.source / "new.cpp")
        subprocess.run(["git", "-C", self.root, "add", "src"], check=True)
        (self.baselines / "session.txt").write_text(f"{changed}\n{after}\n", encoding="utf-8")
        (self.baselines / "output.txt").write_text(moved + "\n", encoding="utf-8")
        (self.baselines / "storage.txt").write_text(split + "\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, revision)

        pairs = [f"session {original} => session {changed}", f"session {before} => session {after}",
                 f"session {moved} => output {moved}", f"storage {incoming} => storage {split}"]
        self.write_migrations(revision, *pairs)
        graph.compare_revision(self.root, revision)
        self.write_migrations(revision, *pairs, pairs[0])
        with self.assertRaises(ValueError):
            graph.compare_revision(self.root, revision)

    def test_source_and_header_migrations_require_git_rename_evidence(self):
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

    def test_split_cannot_feed_an_existing_group_or_combine_two_owners(self):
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
        self.write_migrations(revision, f"session {first} => new {first}", f"world {second} => new {second}")
        with self.assertRaisesRegex(ValueError, "Expected a split"):
            graph.compare_revision(self.root, revision)

    @mock.patch.object(graph.subprocess, "check_output")
    def test_nested_backups_never_authorize_active_exceptions(self, listing):
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        (directory / "session.txt").write_text("unapproved\n", encoding="utf-8")
        listing.side_effect = ["src/components/baselines/session.txt\n"
                               "src/components/baselines/archive/session.txt\n", "", "unapproved\n"]
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, "a" * 40)

    def test_data_members_cannot_replace_method_dependencies(self):
        self.assertFalse(graph.same_function("_ZN3Foo4readEi", "_ZN3Foo4readE"))

    def test_inactive_components_cannot_keep_old_allowances(self):
        directory = self.source / "components" / "baselines"
        directory.mkdir(parents=True)
        (directory / "retired.txt").write_text("stale\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Inactive"):
            graph.check_baseline_owners(directory, {"live": graph.Component(1, "B", frozenset())})

    def test_migrations_cannot_trade_deletions_for_unrelated_debt_or_growth(self):
        original = "caller.cpp -> storage symbol _Z4readi"
        changed = "caller.cpp -> storage symbol _Z4readl"
        another = "caller.cpp -> storage symbol _Z4readc"
        unrelated = "caller.cpp -> storage symbol _Z5writei"
        revision = self.prepare_revision({"session": [original, "retired.cpp -> storage include disk.h",
                                                      "removed.cpp -> storage include disk.h"]})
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
                (self.baselines / "session.txt").write_text("".join(f"{item}\n" for item in entries),
                                                          encoding="utf-8")
                self.write_migrations(revision, *pairs)
                with self.assertRaises(ValueError):
                    graph.compare_revision(self.root, revision)

    def test_cmake_rejects_a_forbidden_source_in_a_nested_object_library(self):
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

    def test_symbol_check_rejects_missing_and_forbidden_names(self):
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

    def test_make_inventory_retains_duplicates_and_detects_flag_or_source_drift(self):
        manifest = "SOURCES := one.cpp two.cpp\nROTS_CPPFLAGS := -Ione\nROTS_CXXFLAGS := -m32\n"
        expected = parity.inventory(manifest)
        self.assertEqual(expected, parity.inventory(manifest.replace("one.cpp two.cpp", "two.cpp one.cpp")))
        for token in ("one.cpp", "-Ione", "-m32"):
            with self.subTest(token=token):
                self.assertNotEqual(expected, parity.inventory(manifest.replace(token, f"{token} {token}")))
                self.assertNotEqual(expected, parity.inventory(manifest.replace(token, "")))
        with self.assertRaises(ValueError):
            parity.inventory("SOURCES = $(NOT_EXPANDED)")


if __name__ == "__main__":
    unittest.main()
