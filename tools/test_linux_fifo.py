#!/usr/bin/env python3
"""Run the same glibc FIFO probe on Linux and an optional ReliefNT guest."""

import argparse
from pathlib import Path
import subprocess

from arch_guest import ROOT, compile_guest, run_guest

SOURCE = ROOT / "kernel/reliefnt/tools/tests/fifo_abi_test.c"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--disk", type=Path, help="also run on a copy of this Arch/ReliefOS disk")
    parser.add_argument("--firmwares", default="bios")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    probe = output / "fifo-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2", "-Wall", "-Wextra", "-Werror", SOURCE])
    host = subprocess.run([probe], check=True, cwd=ROOT, capture_output=True, text=True, timeout=30)
    (output / "linux.log").write_text(host.stdout + host.stderr)
    if "[fifo] DONE failures=0" not in host.stdout:
        raise SystemExit("the Linux FIFO probe did not report success")
    print(host.stdout, end="")
    if args.disk:
        check = output / "fifo.sh"
        check.write_text("""set -euo pipefail
chmod 0755 ./fifo-probe
./fifo-probe > fifo.log 2>&1 || { cat fifo.log; exit 1; }
cat fifo.log
grep -Fq '[fifo] DONE failures=0' fifo.log
""")
        run_guest(args.disk, output / "guest", check, probe, firmwares=args.firmwares)



if __name__ == "__main__":
    main()
