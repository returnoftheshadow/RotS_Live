"""Exercise the component checks with deliberately broken build inputs."""

import contextlib
import io
import json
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

    def test_rejects_invalid_ownership_or_edges(self):
        for text in (
            "",
            "../bad|0|A|file.cpp||",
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
        listing.side_effect = ["src/components/baselines/first.txt\n"]
        with self.assertRaisesRegex(ValueError, "new exceptions"):
            graph.compare_revision(self.root, "a" * 40)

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
