"""Negative tests for CMake target/source guards, symbol checks, and rotstool_isolation.py."""

from __future__ import annotations

from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile

REPO_ROOT = Path(__file__).resolve().parents[1]
GUARDS = REPO_ROOT / "src/cmake/RotsGuards.cmake"
SYMBOL_CHECKER = REPO_ROOT / "src/cmake/check_binary_symbols.cmake"
ISOLATION_SCRIPT = REPO_ROOT / "tests/rotstool_isolation.py"
TIMEOUT_SECONDS = 30


def _configure(cmake_lists: str, scratch: Path, files: tuple[str, ...] = ()) -> subprocess.CompletedProcess[str]:
    """Configure a tiny synthetic CMake project against the real RotsGuards.cmake module."""
    source = scratch / "src"
    build = scratch / "build"
    source.mkdir(parents=True)
    for rel in files:
        target = source / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text("int unused_helper() { return 0; }\n", encoding="utf-8")
    (source / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
    (source / "CMakeLists.txt").write_text(
        f"cmake_minimum_required(VERSION 3.18)\n"
        f"project(guard_negative LANGUAGES CXX)\n"
        f"include(\"{GUARDS.as_posix()}\")\n"
        f"{cmake_lists}\n",
        encoding="utf-8",
    )
    return subprocess.run(
        ["cmake", "-S", str(source), "-B", str(build)],
        capture_output=True,
        text=True,
        timeout=TIMEOUT_SECONDS,
        check=False,
    )


def _cmake_version() -> tuple[int, int]:
    """Return the (major, minor) version of the cmake on PATH, which _configure runs."""
    output = subprocess.run(
        ["cmake", "--version"],
        capture_output=True,
        text=True,
        timeout=TIMEOUT_SECONDS,
        check=False,
    ).stdout
    match = re.match(r"cmake version (\d+)\.(\d+)", output)
    if match is None:
        raise RuntimeError(f"cannot read the cmake version from: {output!r}")
    return int(match.group(1)), int(match.group(2))


def _expect_failure(label: str, result: subprocess.CompletedProcess[str], needle: str) -> None:
    """Assert command failed with the expected diagnostic (ignoring CMake line wrapping)."""
    output = " ".join((result.stdout + " " + result.stderr).split())
    if result.returncode == 0 or needle not in output:
        raise RuntimeError(f"{label}: expected failure containing {needle!r}, got {result.returncode}: {output}")


def _check_symbol_script(scratch: Path) -> None:
    """Verify check_binary_symbols.cmake fails closed on missing, empty, missing-req, and forbidden."""
    scratch.mkdir(parents=True)
    missing = subprocess.run(
        [
            "cmake", "-DNM=nm", f"-DBINARY={scratch / 'does-not-exist'}",
            "-DREQUIRED_SYMBOLS=rotstool::run_rotstool(",
            "-DFORBIDDEN_PATTERNS=run_the_game(",
            "-P", str(SYMBOL_CHECKER),
        ],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    _expect_failure("symbol_missing_binary", missing, "Cannot inspect")

    def make_fake_nm(name: str, stdout: str) -> Path:
        script = scratch / name
        script.write_text(f"#!/bin/sh\nprintf '%s' {stdout!r}\n", encoding="utf-8")
        script.chmod(script.stat().st_mode | stat.S_IXUSR)
        return script

    empty_nm = make_fake_nm("empty_nm.sh", "")
    empty_res = subprocess.run(
        [
            "cmake", f"-DNM={empty_nm}", f"-DBINARY={SYMBOL_CHECKER}",
            "-DREQUIRED_SYMBOLS=rotstool::run_rotstool(",
            "-DFORBIDDEN_PATTERNS=run_the_game(",
            "-P", str(SYMBOL_CHECKER),
        ],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    _expect_failure("symbol_empty_nm", empty_res, "lacks required symbol 'rotstool::run_rotstool('")

    no_req_nm = make_fake_nm("no_req_nm.sh", "00001000 T main\n")
    no_req_res = subprocess.run(
        [
            "cmake", f"-DNM={no_req_nm}", f"-DBINARY={SYMBOL_CHECKER}",
            "-DREQUIRED_SYMBOLS=rotstool::run_rotstool(",
            "-DFORBIDDEN_PATTERNS=run_the_game(",
            "-P", str(SYMBOL_CHECKER),
        ],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    _expect_failure("symbol_missing_required", no_req_res, "lacks required symbol 'rotstool::run_rotstool('")

    forb_nm = make_fake_nm("forb_nm.sh", "00001000 T rotstool::run_rotstool()\n00002000 T run_the_game()\n")
    forb_res = subprocess.run(
        [
            "cmake", f"-DNM={forb_nm}", f"-DBINARY={SYMBOL_CHECKER}",
            "-DREQUIRED_SYMBOLS=rotstool::run_rotstool(",
            "-DFORBIDDEN_PATTERNS=run_the_game(",
            "-P", str(SYMBOL_CHECKER),
        ],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    _expect_failure("symbol_forbidden", forb_res, "contains forbidden symbol 'run_the_game('")


def _check_isolation_script(scratch: Path) -> None:
    """Verify rotstool_isolation.py fails on missing binary and dummy binary lacking dispatcher."""
    scratch.mkdir(parents=True)
    missing = subprocess.run(
        [sys.executable, str(ISOLATION_SCRIPT), str(scratch / "missing-tool")],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    _expect_failure("isolation_missing", missing, "Symbol inspection failed")

    dummy_src = scratch / "dummy.cpp"
    dummy_bin = scratch / "dummy_tool"
    dummy_src.write_text("int main() { return 0; }\n", encoding="utf-8")
    compiled = subprocess.run(
        ["g++", "-g", str(dummy_src), "-o", str(dummy_bin)],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    if compiled.returncode != 0:
        raise RuntimeError(f"failed to compile dummy tool: {compiled.stderr}")
    missing_disp = subprocess.run(
        [sys.executable, str(ISOLATION_SCRIPT), str(dummy_bin)],
        capture_output=True, text=True, timeout=TIMEOUT_SECONDS, check=False,
    )
    _expect_failure("isolation_no_dispatcher", missing_disp, "Missing defined dispatcher")


def main() -> None:
    """Verify unused targets, aliases, interface/object/link-option injections, and symbol checks."""
    with tempfile.TemporaryDirectory(prefix="rotstool-guard-neg-") as tmp:
        root = Path(tmp)

        # 1. Clean allowlisted target passes (includes an INTERFACE_LIBRARY for CMake 3.18 safety).
        clean = _configure(
            "add_library(approved STATIC approved.cpp)\n"
            "add_library(iface_clean INTERFACE)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE approved iface_clean crypt)\n"
            "rots_guard_binary(tool \"harness|net\")\n"
            "rots_guard_allowlist(tool \"approved;iface_clean\" \"crypt\")\n",
            root / "clean",
            ("approved.cpp",),
        )
        if clean.returncode != 0:
            raise RuntimeError(f"clean control failed: {clean.stdout}\n{clean.stderr}")

        # Verify rots_guard_binary reads SOURCE_DIR only inside the non-INTERFACE_LIBRARY guard
        # or its CMake >= 3.19 elseif branch (CMake 3.18 rejects reading SOURCE_DIR on
        # INTERFACE_LIBRARY targets).
        guard_text = GUARDS.read_text(encoding="utf-8")
        guard_lines = guard_text.split("function(rots_guard_allowlist", 1)[0].splitlines()
        iface_branch = 'if(NOT kind STREQUAL "INTERFACE_LIBRARY")'
        cmake_elseif = "elseif(CMAKE_VERSION VERSION_GREATER_EQUAL 3.19)"
        guard_depth = 0
        guard_seen = False
        source_dir_reads = 0
        for raw_line in guard_lines:
            stripped = raw_line.split("#", 1)[0].strip()
            if not stripped:
                continue

            if stripped == iface_branch:
                guard_depth = 1
                guard_seen = True
                continue

            if guard_depth > 0:
                if stripped.startswith("if("):
                    guard_depth += 1
                    continue

                if stripped == "endif()":
                    guard_depth -= 1
                    continue

                if guard_depth == 1 and stripped == cmake_elseif:
                    continue

            if "SOURCE_DIR)" in stripped:
                source_dir_reads += 1
                if guard_depth == 0:
                    raise RuntimeError(
                        f"rots_guard_binary reads SOURCE_DIR outside INTERFACE_LIBRARY guard: {stripped}"
                    )

        if not guard_seen or source_dir_reads == 0:
            raise RuntimeError("rots_guard_binary must guard SOURCE_DIR inside non-INTERFACE_LIBRARY")

        # 1b. Relative INTERFACE_SOURCES appended via set_property inside a forbidden subdirectory
        #     must be caught (not resolved against PROJECT_SOURCE_DIR).
        iface_rel = _configure(
            "file(WRITE \"${CMAKE_CURRENT_SOURCE_DIR}/harness/CMakeLists.txt\"\n"
            "  \"add_library(iface_rel INTERFACE)\\n\"\n"
            "  \"set_property(TARGET iface_rel APPEND PROPERTY INTERFACE_SOURCES helper.cpp)\\n\")\n"
            "add_subdirectory(harness)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE iface_rel)\n"
            "rots_guard_binary(tool \"harness|net\")\n",
            root / "iface_relative_subdir_forbidden",
            ("harness/helper.cpp",),
        )
        # CMake 3.18 cannot read SOURCE_DIR on an INTERFACE_LIBRARY, so there the guard fails
        # closed instead of finding helper.cpp under harness/.
        if _cmake_version() >= (3, 19):
            iface_rel_needle = "reaches helper.cpp"
        else:
            iface_rel_needle = "cannot resolve relative INTERFACE_SOURCES 'helper.cpp'"
        _expect_failure("iface_relative_subdir_forbidden", iface_rel, iface_rel_needle)

        # 2. Unused forbidden archive (no calls from main.cpp) is rejected.
        unused_target = _configure(
            "add_library(forbidden STATIC forbidden.cpp)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE forbidden)\n"
            "rots_guard_allowlist(tool \"approved\" \"crypt\")\n",
            root / "unused_target",
            ("forbidden.cpp",),
        )
        _expect_failure("unused_target", unused_target, "links unapproved target 'forbidden'")

        # 3. Transitive ALIAS target is rejected.
        trans_alias = _configure(
            "add_library(forbidden STATIC forbidden.cpp)\n"
            "add_library(Forbidden::alias ALIAS forbidden)\n"
            "add_library(approved STATIC approved.cpp)\n"
            "target_link_libraries(approved PRIVATE Forbidden::alias)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE approved)\n"
            "rots_guard_allowlist(tool \"approved\" \"crypt\")\n",
            root / "trans_alias",
            ("approved.cpp", "forbidden.cpp"),
        )
        _expect_failure("trans_alias", trans_alias, "links unapproved target 'forbidden'")

        # 4. Unused INTERFACE library pulling in an unapproved target is rejected.
        iface_lib = _configure(
            "add_library(forbidden STATIC forbidden.cpp)\n"
            "add_library(approved INTERFACE)\n"
            "target_link_libraries(approved INTERFACE forbidden)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE approved)\n"
            "rots_guard_allowlist(tool \"approved\" \"crypt\")\n",
            root / "iface_lib",
            ("forbidden.cpp",),
        )
        _expect_failure("iface_lib", iface_lib, "links unapproved target 'forbidden'")

        # 5. $<LINK_ONLY:forbidden> is rejected.
        link_only = _configure(
            "add_library(forbidden STATIC forbidden.cpp)\n"
            "add_library(approved INTERFACE)\n"
            "target_link_libraries(approved INTERFACE $<LINK_ONLY:forbidden>)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE approved)\n"
            "rots_guard_allowlist(tool \"approved\" \"crypt\")\n",
            root / "link_only",
            ("forbidden.cpp",),
        )
        _expect_failure("link_only", link_only, "links unapproved target 'forbidden'")

        # 6. $<TARGET_OBJECTS:forbidden> is rejected.
        target_objs = _configure(
            "add_library(forbidden OBJECT forbidden.cpp)\n"
            "add_executable(tool main.cpp $<TARGET_OBJECTS:forbidden>)\n"
            "rots_guard_allowlist(tool \"approved\" \"crypt\")\n",
            root / "target_objs",
            ("forbidden.cpp",),
        )
        _expect_failure("target_objs", target_objs, "links unapproved target 'forbidden'")

        # 7. INTERFACE_SOURCES injection is rejected by both guards.
        iface_src = _configure(
            "add_library(approved INTERFACE)\n"
            "target_sources(approved INTERFACE \"${CMAKE_CURRENT_SOURCE_DIR}/net/leak.cpp\")\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE approved)\n"
            "rots_guard_binary(tool \"harness|net\")\n",
            root / "iface_src",
            ("net/leak.cpp",),
        )
        _expect_failure("iface_src", iface_src, "reaches")

        # 8. LINK_OPTIONS (-lm, LINKER:, SHELL:, -Wl, lists, -framework) and unapproved system library are rejected.
        link_opt = _configure(
            "add_library(approved STATIC approved.cpp)\n"
            "target_link_options(approved INTERFACE -lm)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE approved)\n"
            "rots_guard_allowlist(tool \"approved\" \"crypt\")\n",
            root / "link_opt",
            ("approved.cpp",),
        )
        _expect_failure("link_opt", link_opt, "links unapproved option '-lm'")

        for label, option, expected in (
            ("linker_prefix", "LINKER:-lcrypt", "links unapproved option 'LINKER:-lcrypt'"),
            ("wl_list", "-Wl,--no-as-needed,-lcrypt", "links unapproved option '-Wl,--no-as-needed,-lcrypt'"),
            ("shell_framework", "\"SHELL:-framework Security\"", "links unapproved archive option 'SHELL:-framework Security'"),
            ("single_framework", "\"-framework Security\"", "links unapproved archive option '-framework Security'"),
        ):
            option_result = _configure(
                "add_library(approved STATIC approved.cpp)\n"
                f"target_link_options(approved INTERFACE {option})\n"
                "add_executable(tool main.cpp)\n"
                "target_link_libraries(tool PRIVATE approved)\n"
                "rots_guard_allowlist(tool \"approved\" \"\")\n",
                root / label,
                ("approved.cpp",),
            )
            _expect_failure(label, option_result, expected)

        bad_lib = _configure(
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE m)\n"
            "rots_guard_allowlist(tool \"\" \"crypt\")\n",
            root / "bad_lib",
        )
        _expect_failure("bad_lib", bad_lib, "links unapproved library 'm'")

        # 9. Forbidden source directory (harness/ and net/) is rejected.
        bad_dir = _configure(
            "add_library(hobj STATIC harness/leak.cpp)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE hobj)\n"
            "rots_guard_binary(tool \"harness|net\")\n",
            root / "bad_dir",
            ("harness/leak.cpp",),
        )
        _expect_failure("bad_dir", bad_dir, "reaches harness/leak.cpp through hobj")

        bad_net = _configure(
            "add_library(nobj STATIC net/leak.cpp)\n"
            "add_executable(tool main.cpp)\n"
            "target_link_libraries(tool PRIVATE nobj)\n"
            "rots_guard_binary(tool \"harness|net\")\n",
            root / "bad_net",
            ("net/leak.cpp",),
        )
        _expect_failure("bad_net", bad_net, "reaches net/leak.cpp through nobj")

        # 10. check_binary_symbols.cmake and rotstool_isolation.py negative controls.
        _check_symbol_script(root / "symbols")
        _check_isolation_script(root / "isolation")

    print("Dependency guard and symbol checker negative tests passed")


if __name__ == "__main__":
    main()
