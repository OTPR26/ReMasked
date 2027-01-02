#!/usr/bin/env python3
"""Apply Majora ReMasked Switch patches to a pinned MM3D-Switch checkout
and synchronize the Switch NACP version with resources/mm3d/release-version.txt.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import subprocess
import sys


REPO = Path(__file__).resolve().parents[3]
PATCH = Path(__file__).resolve().parent / "remasked-switch.patch"
VERSION_FILE = REPO / "resources/mm3d/release-version.txt"
UPSTREAM_PIN = "08f6872"


def read_release_version() -> str:
    value = VERSION_FILE.read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.]+)?", value):
        raise ValueError(f"Invalid release version in {VERSION_FILE}: {value!r}")
    return value


def apply_patch(engine: Path, version: str) -> None:
    if not (engine / "CMakeLists.txt").is_file():
        raise FileNotFoundError(f"Not an MM3D-Switch checkout: {engine}")
    check = subprocess.run(
        ["git", "-C", str(engine), "apply", "--check", str(PATCH)],
        capture_output=True,
        text=True,
    )
    if check.returncode != 0:
        raise RuntimeError(f"remasked-switch.patch failed to apply cleanly:\n{check.stderr}")
    subprocess.run(["git", "-C", str(engine), "apply", str(PATCH)], check=True)

    cmake = engine / "CMakeLists.txt"
    text = cmake.read_text(encoding="utf-8")
    updated, count = re.subn(
        r"(project\(Oot3dRecomp VERSION )([0-9]+\.[0-9]+\.[0-9]+)( LANGUAGES C CXX\))",
        rf"\g<1>{version}\g<3>",
        text,
        count=1,
    )
    if count != 1:
        raise RuntimeError("Could not locate project(Oot3dRecomp VERSION ...) in CMakeLists.txt")
    cmake.write_text(updated, encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, required=True, help="Path to MM3D-Switch checkout")
    parser.add_argument("--version", help="Override release version (defaults to release-version.txt)")
    args = parser.parse_args()
    version = args.version or read_release_version()
    apply_patch(args.engine.resolve(), version)
    print(f"Applied Majora ReMasked Switch patch (version {version}, upstream pin {UPSTREAM_PIN})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
