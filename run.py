#!/usr/bin/env python3
"""Run OCCU. Put --profile or --build before any OCCU arguments."""
import argparse
import subprocess
import sys

from build import ROOT, build, executable


def main():
    parser = argparse.ArgumentParser(description=__doc__, add_help=False)
    parser.add_argument("--profile", choices=("release", "debug", "native", "ncurses"), default="release")
    parser.add_argument("--build", action="store_true")
    leading = 0
    while leading < len(sys.argv) - 1:
        token = sys.argv[leading + 1]
        if token == "--profile":
            leading += min(2, len(sys.argv) - 1 - leading)
        elif token.startswith("--profile=") or token == "--build":
            leading += 1
        else:
            break
    options = parser.parse_args(sys.argv[1:leading + 1])
    arguments = sys.argv[leading + 1:]
    configuration = "Debug" if options.profile == "debug" else "Release"
    name = "occu_tui" if options.profile == "ncurses" else "occu"
    binary = executable(ROOT / "build" / options.profile, configuration, name)
    try:
        if options.build or not binary.is_file():
            binary = build(options.profile)
        if not binary.is_file():
            parser.exit(1, "This platform has no configured OCCU executable target.\n")
        return subprocess.run([str(binary), *arguments], check=False).returncode
    except (OSError, subprocess.CalledProcessError) as error:
        parser.exit(getattr(error, "returncode", 1), f"{error}\n")


if __name__ == "__main__":
    sys.exit(main())
