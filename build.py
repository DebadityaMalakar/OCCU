#!/usr/bin/env python3
"""Configure and build OCCU with CMake."""
import argparse
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent
PROFILES = ("release", "debug", "portable", "freestanding", "native", "sanitize", "ncurses")


def build(profile, test=False):
    directory = ROOT / "build" / profile
    configuration = "Debug" if profile in ("debug", "sanitize") else "Release"
    cli = profile not in ("freestanding", "portable", "sanitize")
    settings = {
        "CMAKE_BUILD_TYPE": configuration,
        "OCCU_CLI": "ON" if cli else "OFF",
        "OCCU_NCURSES": "ON" if profile == "ncurses" else "OFF",
        "OCCU_NATIVE": "ON" if profile == "native" else "OFF",
        "OCCU_SANITIZERS": "ON" if profile == "sanitize" else "OFF",
        "BUILD_TESTING": "ON" if test or profile == "sanitize" else "OFF",
    }
    subprocess.run(
        ["cmake", "-S", str(ROOT), "-B", str(directory),
         *(f"-D{key}={value}" for key, value in settings.items())], check=True
    )
    subprocess.run(["cmake", "--build", str(directory), "--config", configuration], check=True)
    if test or profile == "sanitize":
        subprocess.run(
            ["ctest", "--test-dir", str(directory), "-C", configuration, "--output-on-failure"],
            check=True,
        )
    return executable(directory, configuration, "occu_tui" if profile == "ncurses" else "occu")


def executable(directory, configuration, name):
    name += ".exe" if os.name == "nt" else ""
    single_config = directory / name
    return single_config if single_config.is_file() else directory / configuration / name


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", nargs="?", choices=PROFILES, default="release")
    parser.add_argument("--test", action="store_true", help="build and run hosted tests")
    args = parser.parse_args()
    try:
        build(args.profile, args.test)
    except (OSError, subprocess.CalledProcessError) as error:
        parser.exit(getattr(error, "returncode", 1), f"{error}\n")


if __name__ == "__main__":
    main()
