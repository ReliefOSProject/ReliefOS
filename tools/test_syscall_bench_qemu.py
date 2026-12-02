#!/usr/bin/env python3
"""Run the syscall benchmark on the packaged system and print measured cases."""

import argparse
from pathlib import Path
import re

from arch_guest import ROOT, compile_guest, run_guest


def parse(text: str) -> int:
    lines = [ln for ln in text.splitlines() if "[syscall-bench]" in ln]
    for ln in lines:
        print(ln[ln.index("[syscall-bench]"):])
    failures = 0
    if not any("DONE failures=0" in ln for ln in lines):
        print("FAIL: no [syscall-bench] DONE failures=0 marker")
        failures += 1
    return failures



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    probe = output / "syscall-bench"
    compile_guest(probe, ["-static", "-no-pie", "-O2", "-Wall", "-Wextra",
                          ROOT / "kernel/reliefnt/tools/tests/syscall_bench.c"])
    script = output / "syscall-check.sh"
    script.write_text("set -euo pipefail\nchmod 0755 ./syscall-bench\n./syscall-bench\n")
    run_guest(args.disk, output / "guest", script, probe, timeout=args.timeout)
    return parse((output / "guest/bios/serial.log").read_text(errors="replace"))


if __name__ == "__main__":
    raise SystemExit(main())
