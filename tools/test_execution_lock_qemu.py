#!/usr/bin/env python3
"""Run the execution-lock or scheduler probe on a pristine ReliefOS guest."""

import argparse
import json
from pathlib import Path
import re

from arch_guest import ROOT, compile_guest, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--scheduler", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    name = "eevdf_runtime_probe.c" if args.scheduler else "execution_lock_runtime_probe.c"
    probe = output / "execution-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2", "-pthread",
                          ROOT / "kernel/reliefnt/tools/tests" / name])
    check = output / "execution-check.sh"
    check.write_text("set -euo pipefail\nchmod 0755 ./execution-probe\n./execution-probe\n")
    run_guest(args.disk, output / "guest", check, probe, timeout=args.timeout)
    text = (output / "guest/bios/serial.log").read_text(errors="replace")
    if args.scheduler:
        if len(re.findall(r"\[eevdf-probe\] nice=", text)) != 2:
            raise RuntimeError("scheduler probe did not report both workloads")
        return
    samples = [{"processes": int(p), "pages": int(n), "seconds": float(seconds)}
               for p, n, seconds in re.findall(
                   r"\[execution-bench\] processes=(\d+) pages=(\d+) seconds=([\d.]+)", text)]
    if len(samples) != 2:
        raise RuntimeError("execution-lock probe did not report both workloads")
    (output / "result.json").write_text(json.dumps(samples, indent=2) + "\n")


if __name__ == "__main__":
    main()
