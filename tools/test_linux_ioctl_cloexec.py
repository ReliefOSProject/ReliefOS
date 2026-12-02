#!/usr/bin/env python3
"""Run the ioctl close-on-exec ABI probe on Linux and an optional packaged ReliefOS guest."""

import argparse
from pathlib import Path
import re
import subprocess

from arch_guest import ROOT, compile_guest, run_guest

SOURCE = ROOT / "kernel/reliefnt/tools/tests/linux_ioctl_cloexec_test.c"


def parse_probe(text):
    summary = re.search(r"\[ioctl-clex\] DONE checks=(\d+) failures=(\d+) skips=(\d+)", text)
    if not summary:
        raise RuntimeError(f"ioctl probe did not finish:\n{text[-4000:]}")
    return dict(zip(("checks", "failures", "skips"), map(int, summary.groups()), strict=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--disk", type=Path)
    parser.add_argument("--firmwares", default="bios")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    probe = output / "ioctl-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2", "-pthread", "-Wall", "-Wextra", SOURCE])
    host = subprocess.run([probe], cwd=ROOT, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=120)
    (output / "linux.log").write_text(host.stdout)
    report = parse_probe(host.stdout)
    if host.returncode or report["failures"]:
        raise RuntimeError(f"Linux ioctl probe failed: see {output / 'linux.log'}")
    print(host.stdout, end="")
    if args.disk:
        check = output / "ioctl-check.sh"
        check.write_text("""set -euo pipefail
chmod 0755 ./ioctl-probe
./ioctl-probe > ioctl.log 2>&1 || { cat ioctl.log; exit 1; }
cat ioctl.log
grep -Eq '^\\[ioctl-clex\\] DONE checks=[1-9][0-9]* failures=0 skips=[0-9]+$' ioctl.log
if command -v python3 >/dev/null; then
    python3 -c 'import fcntl, os, sys; fd = os.open("/dev/null", os.O_RDONLY | os.O_CLOEXEC); assert fcntl.fcntl(fd, fcntl.F_GETFD) & fcntl.FD_CLOEXEC; print(sys.version)'
fi
""")
        run_guest(args.disk, output / "guest", check, probe, firmwares=args.firmwares)


if __name__ == "__main__":
    main()
