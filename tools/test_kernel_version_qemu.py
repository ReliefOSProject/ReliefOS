#!/usr/bin/env python3
"""Check the packaged kernel release and official e2fsprogs in a real guest."""
import argparse
from pathlib import Path
import re
import tempfile

from arch_guest import ROOT, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, required=True, help="production boot disk")
    parser.add_argument("--release", required=True, help="expected uname release, including suffix")
    parser.add_argument("--smp", type=int, choices=(1, 2), default=2)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9._+-]{1,31}", args.release):
        parser.error("invalid release")
    output = ROOT / "out/tmp"
    output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="kernel-version-", dir=output))
    expected = work / "expected-release"
    expected.write_text(args.release + "\n", encoding="ascii")
    check = work / "check.sh"
    check.write_text(r"""#!/bin/bash
set -euo pipefail
export LC_ALL=C
expected_release=$(< /run/arch-fixture/expected-release)
test "$(uname -r)" = "$expected_release"
test "$(< /proc/sys/kernel/osrelease)" = "$expected_release"
[[ $(< /proc/version) == "ReliefNT version $expected_release ("* ]]
volume=$(mktemp)
trap 'rm -f -- "$volume"' EXIT
truncate -s 32M "$volume"
mkfs.ext4 -F -q "$volume"
test "$(blkid -p -s TYPE -o value "$volume")" = ext4
fsck.ext4 -fn "$volume"
printf 'PASS kernel release %s, procfs and e2fsprogs\n' "$expected_release"
""", encoding="utf-8")
    run_guest(args.image, work / "vm", check, expected, cpus=args.smp)


if __name__ == "__main__":
    main()
