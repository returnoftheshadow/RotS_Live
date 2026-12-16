"""Compare the expanded deploy Makefile with the CMake server inventory."""

import argparse
import re
import shlex
import subprocess
from collections import Counter
from pathlib import Path


def inventory(text: str) -> dict[str, Counter[str]]:
    """Return how often each entry occurs in the server's source and flag variables in text.

    Raise ValueError when one of the variables is missing.
    """
    result = {}
    for name in ("SOURCES", "ROTS_CPPFLAGS", "ROTS_CXXFLAGS"):
        match = re.search(rf"^{name}[ \t]*:=[ \t]*(.*)$", text, re.MULTILINE)
        if not match:
            raise ValueError(f"Missing expanded {name}")

        values = shlex.split(match[1])
        result[name] = Counter(values)
    return result


def main() -> None:
    """Fail if either build drops or adds sources, include paths or compile flags."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    arguments = parser.parse_args()
    manifest = arguments.build / "make-manifest.txt"
    manifest_text = manifest.read_text(encoding="utf-8")
    expected = inventory(manifest_text)
    source = Path(__file__).resolve().parents[1] / "src"
    database = subprocess.check_output(["make", "-C", source, "-pn", "all"], text=True)
    actual = inventory(database)
    differences = []
    for name, values in expected.items():
        if values != actual[name]:
            missing = values - actual[name]
            extra = actual[name] - values
            differences.append(f"{name}: missing {missing}, extra {extra}")

    if differences:
        raise SystemExit("\n".join(differences))

    print(f"Make matches CMake for {len(expected['SOURCES'])} server sources and compile flags")


if __name__ == "__main__":
    main()
