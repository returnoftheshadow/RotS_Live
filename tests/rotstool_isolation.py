"""Check rotstool's offline symbol boundary, or reproduce the pre-extraction baseline."""

from __future__ import annotations

import argparse
import logging
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


# Report inspection errors separately from a valid inspection finding unwanted dependencies.
logger = logging.getLogger(__name__)
# Use the same literal matcher as the executable isolation checks in CTest.
CHECKER = Path(__file__).resolve().parents[1] / "src/cmake/check_binary_symbols.cmake"
# Require the actual dispatcher even if the executable has no forbidden symbols.
DISPATCHER = "rotstool::run_rotstool("
# Check each marker separately because the CMake script stops at the first match.
FORBIDDEN = ("run_the_game(", "init_socket(", "rots_net::", "harness::", "shape_center(")
# Only an explicit baseline run may accept these four dependencies. The harness stays forbidden.
LEGACY = {"run_the_game(", "init_socket(", "rots_net::", "shape_center("}
# Bound each invocation independently, including the negative controls.
TIMEOUT_SECONDS = 30


def _check(tool: Path, forbidden: str, required: str = DISPATCHER, nm_tool: str = "nm") -> subprocess.CompletedProcess[str]:
    """Run the CTest symbol checker for one required and one forbidden marker."""
    return subprocess.run(
        [
            "cmake",
            f"-DNM={nm_tool}",
            f"-DBINARY={tool}",
            f"-DREQUIRED_SYMBOLS={required}",
            f"-DFORBIDDEN_PATTERNS={forbidden}",
            "-P",
            CHECKER,
        ],
        capture_output=True,
        text=True,
        timeout=TIMEOUT_SECONDS,
        check=False,
    )


def _expect_rejection(result: subprocess.CompletedProcess[str], reason: str) -> None:
    """Require the intended diagnostic even when CMake wraps it across multiple lines."""
    words = result.stderr.split()
    diagnostic = " ".join(words)
    if result.returncode == 0 or reason not in diagnostic:
        raise RuntimeError(f"Expected {reason!r}, got exit {result.returncode}: {diagnostic}")


def _check_controls(tool: Path, nm_tool: str = "nm") -> None:
    """Prove the checker fails on inspection errors, missing markers, forbidden symbols, and stripped binaries."""
    with tempfile.TemporaryDirectory(prefix="rotstool-symbols-") as scratch:
        empty = Path(scratch) / "empty"
        missing = _check(empty, "harness::", nm_tool=nm_tool)
        _expect_rejection(missing, "Cannot inspect")
        empty.touch()
        unreadable = _check(empty, "harness::", nm_tool=nm_tool)
        _expect_rejection(unreadable, "Cannot inspect")

        # Verify a stripped copy fails closed on both ELF and Mach-O.
        strip_tool = shutil.which("strip")
        if strip_tool is not None:
            stripped = Path(scratch) / "rotstool-stripped"
            shutil.copy2(tool, stripped)
            strip_result = subprocess.run(
                [strip_tool, stripped],
                capture_output=True,
                text=True,
                timeout=TIMEOUT_SECONDS,
                check=False,
            )
            if strip_result.returncode == 0:
                try:
                    _violations(stripped, nm_tool)
                except RuntimeError as error:
                    print(f"Stripped control rejected as expected: {error}")
                else:
                    raise RuntimeError("Expected stripped binary copy to fail symbol inspection")
            else:
                logger.warning(
                    "Skipping stripped-binary control: strip exited %d: %s",
                    strip_result.returncode,
                    strip_result.stderr.strip(),
                )
        else:
            logger.warning("Skipping stripped-binary control: strip tool not found on PATH")

    # A successful nm invocation without the required symbol must fail even on a clean tool.
    absent = "rotstool::missing_control("
    missing_marker = _check(tool, "harness::", absent, nm_tool=nm_tool)
    _expect_rejection(missing_marker, f"lacks required symbol '{absent}'")
    present = _check(tool, DISPATCHER, nm_tool=nm_tool)
    _expect_rejection(present, f"contains forbidden symbol '{DISPATCHER}'")


def _violations(tool: Path, nm_tool: str = "nm") -> set[str]:
    """Cross-check every CMake verdict against an independent demangled listing."""
    if not tool.is_file() or not os.access(tool, os.X_OK):
        raise RuntimeError(f"Expected an executable file: {tool}")
    definitions = subprocess.run(
        [nm_tool, "-C", "--defined-only", tool],
        capture_output=True,
        text=True,
        timeout=TIMEOUT_SECONDS,
        check=False,
    )
    if definitions.returncode:
        reason = definitions.stderr.strip()
        raise RuntimeError(f"Cannot inspect definitions in {tool}: {reason}")
    defined_lines = definitions.stdout.splitlines()
    if not any(f" T {DISPATCHER}" in line for line in defined_lines):
        raise RuntimeError(f"Missing defined dispatcher {DISPATCHER} in {tool} (wrong or stripped binary)")

    main_symbol = " T _main" if sys.platform == "darwin" else " T main"
    if not any(line.endswith(main_symbol) for line in defined_lines):
        raise RuntimeError(f"Missing main in {tool}")

    # References to forbidden functions in dynamic libraries must still be caught.
    listing = subprocess.run(
        [nm_tool, "-C", tool],
        capture_output=True,
        text=True,
        timeout=TIMEOUT_SECONDS,
        check=False,
    )
    if listing.returncode:
        reason = listing.stderr.strip()
        raise RuntimeError(f"Cannot inspect {tool}: {reason}")

    lines = listing.stdout.splitlines()
    # On macOS, crypt() lives in libSystem.B.dylib and links implicitly without -lcrypt.
    # On Linux, undefined libc symbols may carry a version suffix such as crypt@GLIBC_2.2.5.
    crypt_pattern = re.compile(r"\sU\s+_crypt$" if sys.platform == "darwin" else r"\sU\s+crypt(@|$)")
    if any(crypt_pattern.search(line) for line in lines):
        raise RuntimeError(f"Unexpected reference to libc crypt in {tool}")
    found = set()
    for marker in FORBIDDEN:
        matches = sum(marker in line for line in lines)
        result = _check(tool, marker, nm_tool=nm_tool)
        if matches:
            _expect_rejection(result, f"contains forbidden symbol '{marker}'")
            found.add(marker)
        elif result.returncode:
            reason = result.stderr.strip()
            raise RuntimeError(f"Unexpected failure checking {marker}: {reason}")

        print(f"{marker}  {matches} matches")

    return found


def main() -> int:
    """Return 0 for the requested state, 1 for a mismatch and 2 for a failed inspection."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rotstool", type=Path, help="unstripped executable to inspect")
    parser.add_argument(
        "--nm",
        default="nm",
        help="nm executable to use when inspecting symbols",
    )
    parser.add_argument(
        "--legacy-baseline",
        action="store_true",
        help="require exactly the four known server dependencies before extraction",
    )
    arguments = parser.parse_args()
    nm_tool = arguments.nm
    try:
        tool = arguments.rotstool.resolve(strict=True)
        found = _violations(tool, nm_tool)
        _check_controls(tool, nm_tool)
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        logger.error("Symbol inspection failed: %s", error)
        return 2

    expected = LEGACY if arguments.legacy_baseline else set()
    if found != expected:
        logger.error("Expected %s, found %s", sorted(expected), sorted(found))
        return 1

    print("Legacy baseline reproduced" if arguments.legacy_baseline else "Offline symbol checks passed")
    return 0


if __name__ == "__main__":
    exit_status = main()
    raise SystemExit(exit_status)
