#!/usr/bin/env python3
"""Build and run a Linux OCCU benchmark with its build and host metadata."""
import argparse
import os
from pathlib import Path
import platform
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--flags", default="-O3")
    parser.add_argument("--table-bits", type=int, choices=(4, 8, 12), default=8)
    args = parser.parse_args()
    subprocess.run(["make", "-B", "BUILD=build/measurement", f"CC={args.cc}",
                    f"CFLAGS={args.flags}", "all"], cwd=ROOT, stdout=sys.stderr, check=True)
    compiler = subprocess.check_output([*shlex.split(args.cc), "--version"], text=True)
    print("compiler", compiler.splitlines()[0])
    print("optimization_flags", args.flags)
    print("build_type", "Makefile freestanding static CLI")
    print("system", platform.platform())
    print("target", platform.machine())
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.exists():
        for line in cpuinfo.read_text().splitlines():
            key, _, value = line.partition(":")
            if key.strip() == "model name":
                print("cpu_model", value.strip())
                break
    command = ["build/measurement/occu", "--startup", "aggressive", "--benchmark",
               "--table-bits", str(args.table_bits)]
    if args.table_bits == 12:
        command.extend(["--memory-budget", "128M"])
    print("command", shlex.join(command), flush=True)
    subprocess.run(command, cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
