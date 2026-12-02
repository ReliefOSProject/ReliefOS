#!/usr/bin/env python3
"""Run the native chroot probe, including glibc dynamic exec, in a disposable guest."""

import argparse
from pathlib import Path

from arch_guest import ROOT, compile_guest, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    source = ROOT / "kernel/reliefnt/tools/tests/chroot_runtime_probe.c"
    runner, target = output / "chroot-runner", output / "chroot-target"
    compile_guest(runner, ["-static", "-no-pie", "-O2", source])
    compile_guest(target, ["-fPIE", "-pie", "-O2", source])
    check = output / "chroot-check.sh"
    check.write_text("""set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/bin" "$work/lib64" "$work/lib" "$work/nested"
printf inside > "$work/marker"
ln -s /marker "$work/absolute"
ln -s ../../marker "$work/relative"
install -m755 ./chroot-target "$work/bin/probe"
for member in libc.so.6 ld-linux-x86-64.so.2; do
    install -m755 "/usr/lib/$member" "$work/lib/$member"
done
ln -s ../lib/ld-linux-x86-64.so.2 "$work/lib64/ld-linux-x86-64.so.2"
chmod 0755 ./chroot-runner
./chroot-runner "$work"
""")
    run_guest(args.disk, output / "guest", check, runner, target)


if __name__ == "__main__":
    main()
